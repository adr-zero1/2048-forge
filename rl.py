import argparse
import os
import sys
import time
from collections import deque

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

MODEL_FILE = "rl_model.pth"
PROGRESS_FILE = "rl_progress.txt"
REPLAY_FILE = "rl_replay.txt"
STOP_FILE = "rl_stop"

LEVELS = 16
POINTS_SCALE = 512.0


def slide_row(row):
    out, points, can_merge = [], 0, False
    for v in row:
        if v == 0:
            continue
        if can_merge and out[-1] == v and v < LEVELS - 1:
            out[-1] = v + 1
            points += 2 ** (v + 1)
            can_merge = False
        else:
            out.append(v)
            can_merge = True
    return out + [0] * (4 - len(out)), points


def build_tables():
    left = np.zeros((65536, 4), np.uint8)
    right = np.zeros((65536, 4), np.uint8)
    gain = np.zeros(65536, np.float32)
    for code in range(65536):
        row = [(code >> 12) & 15, (code >> 8) & 15, (code >> 4) & 15, code & 15]
        left[code], gain[code] = slide_row(row)
        right[code] = slide_row(row[::-1])[0][::-1]
    return left, right, gain


LEFT, RIGHT, GAIN = build_tables()
ROW_CODE = np.array([4096, 256, 16, 1], np.int64)


def afterstates(boards):
    rows = boards.astype(np.int64) @ ROW_CODE
    cols = boards.transpose(0, 2, 1).astype(np.int64) @ ROW_CODE
    after = np.stack([LEFT[rows], RIGHT[cols].transpose(0, 2, 1),
                      RIGHT[rows], LEFT[cols].transpose(0, 2, 1)], axis=1)
    across, down = GAIN[rows].sum(1), GAIN[cols].sum(1)
    points = np.stack([across, down, across, down], axis=1)
    valid = (after != boards[:, None]).any(axis=(2, 3))
    return after, points, valid


def add_tiles(boards, rng):
    flat = boards.reshape(len(boards), 16)
    draw = rng.random(flat.shape)
    draw[flat != 0] = -1
    cell = draw.argmax(1)
    level = np.where(rng.random(len(boards)) < 0.9, 1, 2).astype(np.uint8)
    flat[np.arange(len(boards)), cell] = level
    return cell, level


def new_boards(count, rng):
    boards = np.zeros((count, 4, 4), np.uint8)
    add_tiles(boards, rng)
    add_tiles(boards, rng)
    return boards


class ValueNet(nn.Module):
    def __init__(self, channels=96, hidden=256):
        super().__init__()
        self.across = nn.Conv2d(LEVELS, channels, (1, 2))
        self.down = nn.Conv2d(LEVELS, channels, (2, 1))
        self.across2 = nn.Conv2d(channels, channels, (1, 2))
        self.down2 = nn.Conv2d(channels, channels, (2, 1))
        self.norm = nn.LayerNorm(channels * 58)
        self.fc = nn.Linear(channels * 58, hidden)
        self.out = nn.Linear(hidden, 1)
        nn.init.zeros_(self.out.weight)
        nn.init.zeros_(self.out.bias)

    def forward(self, boards):
        x = F.one_hot(boards.long(), LEVELS).permute(0, 3, 1, 2).float()
        a, d = F.relu(self.across(x)), F.relu(self.down(x))
        parts = [a, d, F.relu(self.across2(a)), F.relu(self.down2(a)),
                 F.relu(self.across2(d)), F.relu(self.down2(d))]
        x = torch.cat([p.flatten(1) for p in parts], 1)
        return self.out(F.relu(self.fc(self.norm(x)))).squeeze(1)


def random_symmetry(boards):
    turns = int(torch.randint(4, (1,)))
    if turns:
        boards = torch.rot90(boards, turns, (1, 2))
    return boards.transpose(1, 2) if torch.rand(1) < 0.5 else boards


def write_text(path, text):
    with open(path + ".tmp", "w") as f:
        f.write(text)
    try:
        os.replace(path + ".tmp", path)
    except PermissionError:
        pass


class Agent:
    def __init__(self, games, device, seed=None):
        self.device = device
        self.rng = np.random.default_rng(seed)
        self.net = ValueNet().to(device)
        self.optimizer = torch.optim.Adam(self.net.parameters(), lr=5e-4, eps=1e-5)
        self.rollout = 16
        self.batch = 1024
        self.trace = 0.6
        self.boards = new_boards(games, self.rng)
        self.scores = np.zeros(games)

        self.games = 0
        self.moves = 0
        self.seconds = 0.0
        self.best_score = 0
        self.best_tile = 0
        self.history = []
        self.recent = deque(maxlen=500)
        self.start_recording()

    def start_recording(self):
        self.record_start = self.boards[0].copy()
        self.record_moves = []

    def save_recording(self):
        values = [str(2 ** int(v)) if v else "0" for v in self.record_start.flat]
        lines = ["2048replay 1", f"{self.games} {int(self.scores[0])}", " ".join(values), str(len(self.record_moves))]
        lines += [f"{d} {cell} {value}" for d, cell, value in self.record_moves]
        write_text(REPLAY_FILE, "\n".join(lines) + "\n")

    @torch.no_grad()
    def values(self, boards):
        return self.net(torch.from_numpy(boards).to(self.device)).cpu().numpy()

    def best_moves(self, boards):
        after, points, valid = afterstates(boards)
        n = len(boards)
        q = points / POINTS_SCALE + self.values(after.reshape(n * 4, 4, 4)).reshape(n, 4)
        q[~valid] = -np.inf
        return after, points, valid.any(1), q

    def play(self):
        n, every = len(self.boards), np.arange(len(self.boards))
        seen, gains, nexts, ends, own = [], [], [], [], []
        after, points, _, q = self.best_moves(self.boards)
        for _ in range(self.rollout):
            move = q.argmax(1)
            state = after[every, move]
            self.scores += points[every, move]
            own.append(q[every, move] - points[every, move] / POINTS_SCALE)
            seen.append(state)
            self.boards = state.copy()
            cell, level = add_tiles(self.boards, self.rng)
            self.record_moves.append((int(move[0]), int(cell[0]), 2 ** int(level[0])))

            after, points, alive, q = self.best_moves(self.boards)
            nexts.append(np.where(alive, q.max(1), 0))
            gains.append(np.where(alive, points[every, q.argmax(1)], 0) / POINTS_SCALE)
            ends.append(~alive)
            if not alive.all():
                over = np.flatnonzero(~alive)
                self.finish_games(over)
                after[over], points[over], _, q[over] = self.best_moves(self.boards[over])
        self.moves += n * self.rollout

        targets = np.empty((self.rollout, n), np.float32)
        carry = nexts[-1]
        targets[-1] = carry
        for t in range(self.rollout - 2, -1, -1):
            later = gains[t] + self.trace * targets[t + 1] + (1 - self.trace) * own[t + 1]
            targets[t] = np.where(ends[t], 0, later)
        return np.concatenate(seen), targets.reshape(-1)

    def finish_games(self, which):
        for i in which:
            top = int(self.boards[i].max())
            self.games += 1
            self.recent.append((self.scores[i], top))
            self.best_score = max(self.best_score, int(self.scores[i]))
            self.best_tile = max(self.best_tile, 2 ** top)
        if which[0] == 0:
            self.save_recording()
        self.boards[which] = new_boards(len(which), self.rng)
        self.scores[which] = 0
        if which[0] == 0:
            self.start_recording()

    def learn(self, boards, targets):
        boards = torch.from_numpy(boards).to(self.device)
        targets = torch.from_numpy(targets).to(self.device)
        order = torch.randperm(len(boards), device=self.device)
        for part in order.split(self.batch):
            loss = F.smooth_l1_loss(self.net(random_symmetry(boards[part])), targets[part])
            self.optimizer.zero_grad(set_to_none=True)
            loss.backward()
            nn.utils.clip_grad_norm_(self.net.parameters(), 1.0)
            self.optimizer.step()


    def average(self):
        return float(np.mean([s for s, _ in self.recent])) if self.recent else 0.0

    def reached(self, tile):
        level = int(np.log2(tile))
        return 100.0 * np.mean([top >= level for _, top in self.recent]) if self.recent else 0.0

    def write_progress(self, state, speed):
        points = self.history
        if len(points) > 100:
            points = [points[i] for i in np.linspace(0, len(points) - 1, 100).astype(int)]
        write_text(PROGRESS_FILE, "\n".join([
            "2048rl 1",
            f"state {state}",
            f"time {int(time.time())}",
            f"games {self.games}",
            f"moves {self.moves}",
            f"speed {int(speed)}",
            f"seconds {int(self.seconds)}",
            f"average {int(self.average())}",
            f"best_score {self.best_score}",
            f"best_tile {self.best_tile}",
            f"reach512 {self.reached(512):.0f}",
            f"reach1024 {self.reached(1024):.0f}",
            f"reach2048 {self.reached(2048):.0f}",
            f"history {len(points)} " + " ".join(str(int(a)) for _, a in points)]) + "\n")

    def save(self):
        torch.save({"net": self.net.state_dict(), "optimizer": self.optimizer.state_dict(),
                    "games": self.games, "moves": self.moves, "seconds": self.seconds,
                    "best_score": self.best_score, "best_tile": self.best_tile,
                    "history": self.history,
                    "boards": torch.from_numpy(self.boards.copy()),
                    "scores": torch.from_numpy(self.scores.astype(np.float32)),
                    "recent": [(float(s), int(t)) for s, t in self.recent]}, MODEL_FILE + ".tmp")
        os.replace(MODEL_FILE + ".tmp", MODEL_FILE)

    def load(self):
        data = torch.load(MODEL_FILE, map_location=self.device, weights_only=True)
        self.net.load_state_dict(data["net"])
        self.optimizer.load_state_dict(data["optimizer"])
        self.games, self.moves, self.seconds = data["games"], data["moves"], data["seconds"]
        self.best_score, self.best_tile = data["best_score"], data["best_tile"]
        self.history = [tuple(p) for p in data["history"]]
        self.recent.extend(tuple(p) for p in data.get("recent", []))
        if "boards" in data and len(data["boards"]) == len(self.boards):
            self.boards = data["boards"].cpu().numpy().copy()
            self.scores = data["scores"].cpu().numpy().astype(np.float64)
            self.boards[:1] = new_boards(1, self.rng)
            self.scores[0] = 0
        self.start_recording()


class Chart:
    def __init__(self):
        import matplotlib.pyplot as plt
        self.plt = plt
        plt.ion()
        self.figure, self.axes = plt.subplots(figsize=(8, 5))

    def update(self, history):
        self.axes.clear()
        self.axes.plot([g for g, _ in history], [a for _, a in history])
        self.axes.set_xlabel("Games played")
        self.axes.set_ylabel("Average score of the last 500 games")
        self.plt.pause(0.01)


def pick_device(name):
    if name != "auto":
        return torch.device(name)
    if torch.cuda.is_available():
        return torch.device("cuda")
    return torch.device("mps" if torch.backends.mps.is_available() else "cpu")


def main():
    parser = argparse.ArgumentParser(description="Train a neural network to play 2048")
    parser.add_argument("--fresh", action="store_true", help="forget the saved agent")
    parser.add_argument("--minutes", type=float, default=0, help="stop after this long")
    parser.add_argument("--games", type=int, default=512, help="games played at the same time")
    parser.add_argument("--device", default="auto", help="auto, cpu, mps or cuda")
    parser.add_argument("--seed", type=int, default=None)
    parser.add_argument("--plot", action="store_true", help="show a live chart")
    parser.add_argument("--from-game", action="store_true", help="stop when the game closes")
    args = parser.parse_args()

    os.chdir(os.path.dirname(os.path.abspath(__file__)))
    if os.path.exists(STOP_FILE):
        os.remove(STOP_FILE)
    if args.from_game and hasattr(os, "nice"):
        os.nice(5)
    torch.set_num_threads(max(1, min(4, (os.cpu_count() or 2) // 2)))
    if args.seed is not None:
        torch.manual_seed(args.seed)

    device = pick_device(args.device)
    agent = Agent(args.games, device, args.seed)
    if os.path.exists(MODEL_FILE) and not args.fresh:
        agent.load()
        print(f"Continuing after {agent.games:,} games")
    chart = Chart() if args.plot else None
    parent = os.getppid()
    print(f"Training on {device}, {args.games} games at once. Ctrl+C to stop.", flush=True)

    started = last = last_save = time.time()
    last_moves, speed = agent.moves, 0
    agent.write_progress("training", 0)
    try:
        while not os.path.exists(STOP_FILE):
            agent.learn(*agent.play())
            now = time.time()
            if now - last >= 2:
                agent.seconds += now - last
                speed = (agent.moves - last_moves) / (now - last)
                last, last_moves = now, agent.moves
                if agent.recent:
                    agent.history.append((agent.games, agent.average()))
                    if len(agent.history) > 2000:
                        agent.history = agent.history[::2]
                agent.write_progress("training", speed)
                if chart:
                    chart.update(agent.history)
                if int(now - started) // 10 != int(now - started - 2) // 10:
                    print(f"{agent.seconds:6.0f}s  games {agent.games:>7,}  average {agent.average():>7,.0f}  "
                          f"512: {agent.reached(512):3.0f}%  1024: {agent.reached(1024):3.0f}%  "
                          f"2048: {agent.reached(2048):3.0f}%  {speed:,.0f} moves/s", flush=True)
            if now - last_save > 60:
                agent.save()
                last_save = now
            if args.minutes and now - started > args.minutes * 60:
                break
            if args.from_game and hasattr(os, "getppid") and os.name != "nt" and os.getppid() != parent:
                break
    except KeyboardInterrupt:
        pass
    agent.save()
    agent.write_progress("stopped", 0)
    if os.path.exists(STOP_FILE):
        os.remove(STOP_FILE)
    print(f"Saved after {agent.games:,} games. Run it again to continue.")


if __name__ == "__main__":
    sys.exit(main())
