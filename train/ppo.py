"""
PPO self-play training for the Othello AI.

    python train/ppo.py --name smoke --steps 1000000     # quick check
    python train/ppo.py --name run1  --steps 10000000    # full run

A "step" is one learner move. Each iteration plays --rollout moves in each of --envs
games against opponents drawn from a pool (the current policy or past snapshots),
then runs PPO on them.

Outputs in runs/<name>/:
    log.csv                   one row per iteration (learning curve for the report)
    ckpt.pt                   latest PyTorch weights and optimizer state
    othello_net.bin           weights for the C server (format in model.py)
    othello_net_samples.bin   positions + expected outputs for the C parity test
"""

import argparse
import copy
import csv
import math
import time

import numpy as np
import torch
import torch.nn as nn
from torch.distributions import Categorical

from model import OthelloNet, export_samples, export_weights
from othello_env import (ROOT, NetAgent, PositionalAgent, RandomAgent, Rules,
                         SelfPlayEnv, play_match)


def parse_args():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--name", default="run")
    p.add_argument("--steps", type=int, default=10_000_000, help="total learner moves")
    p.add_argument("--envs", type=int, default=256, help="games played in parallel")
    p.add_argument("--rollout", type=int, default=128, help="learner moves per game per iteration")
    p.add_argument("--epochs", type=int, default=4)
    p.add_argument("--minibatches", type=int, default=8)
    p.add_argument("--lr", type=float, default=2.5e-4, help="decays linearly to 0")
    p.add_argument("--gamma", type=float, default=1.0)
    p.add_argument("--lam", type=float, default=0.95)
    p.add_argument("--clip", type=float, default=0.2)
    p.add_argument("--vf-coef", type=float, default=0.5)
    p.add_argument("--ent-coef", type=float, default=0.01)
    p.add_argument("--max-grad-norm", type=float, default=0.5)
    p.add_argument("--channels", type=int, default=64)
    p.add_argument("--blocks", type=int, default=3)
    p.add_argument("--groups", type=int, default=8,
                   help="games are split into groups; each group gets its own opponent per iteration")
    p.add_argument("--p-latest", type=float, default=0.5,
                   help="chance a group plays the current policy rather than a past snapshot")
    p.add_argument("--snapshot-every", type=int, default=10, help="iterations between pool snapshots")
    p.add_argument("--pool-size", type=int, default=30)
    p.add_argument("--eval-every", type=int, default=10, help="iterations between evaluations")
    p.add_argument("--eval-games", type=int, default=400)
    p.add_argument("--seed", type=int, default=0)
    p.add_argument("--device", default="cuda" if torch.cuda.is_available() else "cpu")
    return p.parse_args()


def frozen(net):
    """An inference-only copy of the network."""
    m = copy.deepcopy(net).eval()
    for p in m.parameters():
        p.requires_grad_(False)
    return m


def evaluate(net, rules, device, games, rng):
    """Score (wins + draws/2) / games of the greedy policy against fixed baselines."""
    me = NetAgent(net, device, greedy=True)
    out = {}
    for name, agent in (("random", RandomAgent()), ("positional", PositionalAgent())):
        w, d, _ = play_match(rules, me, agent, games, rng)
        out[name] = (w + 0.5 * d) / games
    return out


def main():
    a = parse_args()
    out = ROOT / "runs" / a.name
    out.mkdir(parents=True, exist_ok=True)
    rng = np.random.default_rng(a.seed)
    torch.manual_seed(a.seed)
    dev = torch.device(a.device)
    torch.backends.cuda.matmul.allow_tf32 = True
    torch.backends.cudnn.allow_tf32 = True

    rules = Rules()
    net = OthelloNet(a.channels, a.blocks).to(dev)
    opt = torch.optim.Adam(net.parameters(), lr=a.lr, eps=1e-5)
    latest = frozen(net)                     # opponent copy of the current policy
    pool = [frozen(net)]                     # past snapshots

    T, N = a.rollout, a.envs
    batch = T * N
    mb = batch // a.minibatches
    iters = max(1, a.steps // batch)
    print(f"device {dev}, {iters} iterations x {batch} moves = {iters * batch:,} steps")

    env = SelfPlayEnv(rules, N, a.groups, rng)

    def pick_opponents():
        latest.load_state_dict(net.state_dict())
        for g in range(a.groups):
            opp = latest if rng.random() < a.p_latest else pool[rng.integers(len(pool))]
            env.opponents[g] = NetAgent(opp, dev, greedy=False)

    pick_opponents()
    obs, mask = env.reset()

    b_obs = torch.zeros((T, N, 4, 8, 8), device=dev)
    b_mask = torch.zeros((T, N, 64), dtype=torch.bool, device=dev)
    b_act = torch.zeros((T, N), dtype=torch.long, device=dev)
    b_logp = torch.zeros((T, N), device=dev)
    b_val = torch.zeros((T, N), device=dev)
    b_rew = torch.zeros((T, N), device=dev)
    b_done = torch.zeros((T, N), device=dev)

    cols = ["iter", "steps", "minutes", "steps_per_s", "train_win", "train_draw",
            "pi_loss", "v_loss", "entropy", "approx_kl", "clipfrac",
            "eval_random", "eval_positional"]
    logf = open(out / "log.csv", "w", newline="")
    log = csv.writer(logf)
    log.writerow(cols)

    t_start = time.time()
    ev = {"random": math.nan, "positional": math.nan}
    for it in range(1, iters + 1):
        t_it = time.time()
        for g in opt.param_groups:
            g["lr"] = a.lr * (1 - (it - 1) / iters)
        if it > 1:
            pick_opponents()

        # ---- rollout
        wins = draws = games = 0
        o = torch.as_tensor(obs, device=dev)
        m = torch.as_tensor(mask, device=dev)
        for t in range(T):
            with torch.no_grad():
                logits, v = net(o, m)
                dist = Categorical(logits=logits)
                act = dist.sample()
            b_obs[t], b_mask[t], b_act[t] = o, m, act
            b_logp[t], b_val[t] = dist.log_prob(act), v
            obs, mask, rew, done = env.step(act.cpu().numpy())
            b_rew[t] = torch.as_tensor(rew, device=dev)
            b_done[t] = torch.as_tensor(done, dtype=torch.float32, device=dev)
            games += int(done.sum())
            wins += int((rew > 0).sum())
            draws += int((done & (rew == 0)).sum())
            o = torch.as_tensor(obs, device=dev)
            m = torch.as_tensor(mask, device=dev)

        # ---- advantages (GAE); a game's last move has no next state
        with torch.no_grad():
            _, next_v = net(o, m)
        adv = torch.zeros_like(b_rew)
        gae = torch.zeros(N, device=dev)
        for t in reversed(range(T)):
            nv = next_v if t == T - 1 else b_val[t + 1]
            live = 1.0 - b_done[t]
            delta = b_rew[t] + a.gamma * nv * live - b_val[t]
            gae = delta + a.gamma * a.lam * live * gae
            adv[t] = gae
        ret = adv + b_val

        # ---- PPO update
        f_obs, f_mask, f_act = b_obs.reshape(batch, 4, 8, 8), b_mask.reshape(batch, 64), b_act.reshape(-1)
        f_logp, f_adv, f_ret = b_logp.reshape(-1), adv.reshape(-1), ret.reshape(-1)
        stats = np.zeros(5)
        n_mb = 0
        for _ in range(a.epochs):
            perm = torch.randperm(batch, device=dev)
            for s in range(0, batch, mb):
                i = perm[s:s + mb]
                logits, v = net(f_obs[i], f_mask[i])
                dist = Categorical(logits=logits)
                logp = dist.log_prob(f_act[i])
                log_ratio = logp - f_logp[i]
                ratio = log_ratio.exp()
                ad = f_adv[i]
                ad = (ad - ad.mean()) / (ad.std() + 1e-8)
                pi_loss = torch.max(-ad * ratio, -ad * ratio.clamp(1 - a.clip, 1 + a.clip)).mean()
                v_loss = 0.5 * ((v - f_ret[i]) ** 2).mean()
                entropy = dist.entropy().mean()
                loss = pi_loss + a.vf_coef * v_loss - a.ent_coef * entropy
                opt.zero_grad(set_to_none=True)
                loss.backward()
                nn.utils.clip_grad_norm_(net.parameters(), a.max_grad_norm)
                opt.step()
                with torch.no_grad():
                    kl = ((ratio - 1) - log_ratio).mean()
                    clipfrac = ((ratio - 1).abs() > a.clip).float().mean()
                stats += [pi_loss.item(), v_loss.item(), entropy.item(), kl.item(), clipfrac.item()]
                n_mb += 1
        stats /= n_mb

        # ---- snapshots, evaluation, saving
        if it % a.snapshot_every == 0:
            pool.append(frozen(net))
            if len(pool) > a.pool_size:
                pool.pop(0)
        if it % a.eval_every == 0 or it == iters:
            ev = evaluate(net, rules, dev, a.eval_games, rng)
            export_weights(net, out / "othello_net.bin")
            torch.save({"net": net.state_dict(), "opt": opt.state_dict(), "iter": it,
                        "args": vars(a)}, out / "ckpt.pt")

        steps = it * batch
        minutes = (time.time() - t_start) / 60
        sps = batch / (time.time() - t_it)
        win = wins / max(games, 1)
        draw = draws / max(games, 1)
        log.writerow([it, steps, f"{minutes:.2f}", f"{sps:.0f}", f"{win:.3f}", f"{draw:.3f}",
                      *[f"{x:.5f}" for x in stats], f"{ev['random']:.3f}", f"{ev['positional']:.3f}"])
        logf.flush()
        print(f"it {it:4d}/{iters}  {steps / 1e6:6.2f}M steps  {minutes:6.1f} min  {sps:6.0f}/s  "
              f"win {win:.2f}  ent {stats[2]:.2f}  kl {stats[3]:.4f}  "
              f"| vs random {ev['random']:.2f}  vs positional {ev['positional']:.2f}", flush=True)

    export_samples(net, rules, out / "othello_net_samples.bin", rng)
    logf.close()
    print(f"done: {out}")


if __name__ == "__main__":
    main()
