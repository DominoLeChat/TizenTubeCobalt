#!/usr/bin/env python3
# Copyright 2026 The TizenTube Cobalt Authors. All Rights Reserved.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
"""Trains the AudioUpscaler network (starboard/shared/starboard/player/filter/
audio_upscaler.cc) and exports its weights. See README.md.

  upscaler.py build  --data DIR      # features from DIR/<song>/{hires,*}.wav
  upscaler.py train  --data DIR [--val SONG ...] [--hidden 16] [--epochs 10]
  upscaler.py export --model model.pt  > audio_upscaler_model.inc
  upscaler.py apply  --model model.pt in.wav out.wav [--strength 1.0]

The features must match AudioUpscaler::RunFrame() exactly.
"""
import argparse
import glob
import os
import sys

import numpy as np
import scipy.signal as ss
import soundfile as sf

SR = 48000
N = 1024
HOP = 256
NB = N // 2 + 1
K0 = 43    # 2.0 kHz
K1 = 427   # 20.0 kHz
TAU = 0.020
EPS = 1e-10
k = np.arange(NB)
W = np.maximum(2, np.round(0.08 * k)).astype(int)
LO = np.maximum(0, k - W)
HI = np.minimum(NB - 1, k + W)
KH = np.maximum(1, k // 2)
KU = np.minimum(NB - 1, np.round(k * 1.25).astype(int))
WIN = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N)


def stft(x):
    n = (len(x) - N) // HOP + 1
    idx = np.arange(N)[None, :] + HOP * np.arange(n)[:, None]
    return np.fft.rfft(x[idx] * WIN[None, :, None], axis=1)


def _mean(a):
    cs = np.concatenate([np.zeros((a.shape[0], 1)), np.cumsum(a, 1)], 1)
    return (cs[:, HI + 1] - cs[:, LO]) / (HI - LO + 1)


def features(P):
    """P: frames x NB power (mean of channels). Returns frames x NB x 10."""
    a = 1 - np.exp(-HOP / (TAU * SR))
    Ps = ss.lfilter([a], [1, -(1 - a)], P, axis=0)
    M = _mean(P)
    L = 10 * np.log10(P + EPS)
    LM = 10 * np.log10(M + EPS)
    LS = 10 * np.log10(Ps + EPS)
    LR = 10 * np.log10(P.mean(1) + EPS)[:, None]
    flat = 10 * np.log10(np.exp(_mean(np.log(P + EPS))) / (M + EPS) + 1e-12)
    d = np.clip(L - LM, -40, 20)
    d1 = np.vstack([d[:1], d[:-1]])
    d2 = np.vstack([d[:1], d[:1], d[:-2]])
    LMp = np.vstack([LM[:1], LM[:-1]])
    F = np.stack([d / 10, d1 / 10, d2 / 10, np.clip(LS - LM, -40, 20) / 10,
                  np.clip(LM - LR, -80, 20) / 20,
                  np.clip(LM - LM[:, KH], -60, 20) / 20,
                  np.clip(LM[:, KU] - LM, -60, 20) / 20,
                  np.clip(flat, -30, 0) / 10,
                  np.clip(LM - LMp, -20, 20) / 10,
                  np.broadcast_to(k / 512., P.shape)], -1)
    return F.astype(np.float32), M


def load(path):
    x, sr = sf.read(path, dtype='float64', always_2d=True)
    if sr != SR:
        sys.exit(f'{path}: {sr} Hz, resample to 48 kHz first')
    return x[:, :2] if x.shape[1] >= 2 else np.repeat(x, 2, 1)


def build(args):
    rng = np.random.default_rng(0)
    for song in sorted(os.listdir(args.data)):
        hires = load(os.path.join(args.data, song, 'hires.wav'))
        for path in sorted(glob.glob(os.path.join(args.data, song, '*.wav'))):
            name = os.path.basename(path)[:-4]
            x = load(path)
            n = min(len(x), len(hires))
            h = hires[:n]
            x = x[:n]
            gain = np.dot(x[:, 0], h[:, 0]) / np.dot(h[:, 0], h[:, 0])
            out_f, out_y = [], []
            seg = SR * 20
            for s0 in range(0, n - seg // 2, seg):
                P = (np.abs(stft(x[s0:s0 + seg])) ** 2).mean(2)
                H = (np.abs(stft(h[s0:s0 + seg] * gain)) ** 2).mean(2)
                F, M = features(P)
                MH = M[:, KH]
                ref = 10 * np.log10(H.mean(1) + EPS)
                keep = rng.random(len(P)) < 0.25
                cols = slice(K0, K1)
                floor = 10 ** ((ref[keep][:, None] - 60) / 10)
                Y = np.stack(np.broadcast_arrays(
                    P[keep][:, cols], M[keep][:, cols], H[keep][:, cols],
                    floor, MH[keep][:, cols]), -1)
                F = F[keep][:, cols]
                sel = rng.random(F.shape[:2]) < 0.25
                out_f.append(F[sel])
                out_y.append(Y[sel].astype(np.float32))
            np.savez(os.path.join(args.data, f'{song}.{name}.npz'),
                     F=np.concatenate(out_f), Y=np.concatenate(out_y))
            print(song, name, flush=True)


def _torch_model(hidden):
    import torch

    class Net(torch.nn.Module):
        def __init__(self):
            super().__init__()
            self.l1 = torch.nn.Linear(10, hidden)
            self.l2 = torch.nn.Linear(hidden, hidden)
            self.l3 = torch.nn.Linear(hidden, 3)
            torch.nn.init.zeros_(self.l3.weight)
            torch.nn.init.zeros_(self.l3.bias)
            self.l3.bias.data[1:] = -4

        def forward(self, x):
            return self.l3(torch.relu(self.l2(torch.relu(self.l1(x)))))
    return Net()


def _loss(torch, out, Y):
    gain = 12 * torch.tanh(out[:, 0] / 3)
    fill = -40 + 40 * torch.sigmoid(out[:, 1])
    ext = -60 + 60 * torch.sigmoid(out[:, 2])
    P, M, H, floor, MH = Y.unbind(1)
    pred = P * 10 ** (gain / 10) + M * 10 ** (fill / 10) + MH * 10 ** (ext / 10)
    return (10 * torch.log10(pred + floor) - 10 * torch.log10(H + floor)).abs()


def train(args):
    import torch
    torch.manual_seed(0)
    files = sorted(glob.glob(os.path.join(args.data, '*.npz')))
    def is_val(f):
        return os.path.basename(f).split('.')[0] in args.val
    def stack(fs):
        d = [np.load(f) for f in fs]
        return (torch.from_numpy(np.concatenate([x['F'] for x in d])),
                torch.from_numpy(np.concatenate([x['Y'] for x in d])))
    Ft, Yt = stack([f for f in files if not is_val(f) or args.all])
    net = _torch_model(args.hidden)
    opt = torch.optim.Adam(net.parameters(), lr=3e-3)
    for epoch in range(args.epochs):
        perm = torch.randperm(len(Ft))
        for j in range(0, len(Ft), 8192):
            idx = perm[j:j + 8192]
            loss = _loss(torch, net(Ft[idx]), Yt[idx]).mean()
            opt.zero_grad()
            loss.backward()
            opt.step()
        for group in opt.param_groups:
            group['lr'] *= 0.6
        print('epoch', epoch, float(loss), flush=True)
    torch.save(net.state_dict(), args.model)
    with torch.no_grad():
        for f in files:
            if is_val(f):
                F, Y = stack([f])
                base = (10 * torch.log10(Y[:, 0] + Y[:, 3]) -
                        10 * torch.log10(Y[:, 2] + Y[:, 3])).abs().mean()
                print(os.path.basename(f), 'error %.2f -> %.2f dB' %
                      (base, _loss(torch, net(F), Y).mean()))


def export(args):
    import torch
    sd = torch.load(args.model)
    print('// Generated by .github/tizentube/audio_upscaler/upscaler.py from '
          'the trained\n// model; do not edit.\n')
    print(f'constexpr int kInputs = {sd["l1.weight"].shape[1]};')
    print(f'constexpr int kHidden = {sd["l1.weight"].shape[0]};')
    print(f'constexpr int kOutputs = {sd["l3.weight"].shape[0]};\n')
    print('// Row-major [out][in].')
    for name, key in [('kLayer1Weights', 'l1.weight'), ('kLayer1Bias', 'l1.bias'),
                      ('kLayer2Weights', 'l2.weight'), ('kLayer2Bias', 'l2.bias'),
                      ('kLayer3Weights', 'l3.weight'), ('kLayer3Bias', 'l3.bias')]:
        v = sd[key].numpy().astype(np.float32).ravel()
        rows = ',\n    '.join(', '.join(f'{x:.8g}f' for x in v[i:i + 6])
                              for i in range(0, len(v), 6))
        print(f'constexpr float {name}[{len(v)}] = {{\n    {rows}}};\n')


def apply(args):
    import torch
    w = {k: v.numpy().astype(np.float64)
         for k, v in torch.load(args.model).items()}
    x = load(args.input)
    rng = np.random.default_rng(1)
    pad = np.concatenate([np.zeros((N, 2)), x, np.zeros((N, 2))])
    X = stft(pad)
    P = (np.abs(X) ** 2).mean(2)
    F, M = features(P)
    h = np.maximum(0, F[:, K0:K1] @ w['l1.weight'].T + w['l1.bias'])
    h = np.maximum(0, h @ w['l2.weight'].T + w['l2.bias'])
    o = h @ w['l3.weight'].T + w['l3.bias']
    s = args.strength
    gain = 12 * np.tanh(o[..., 0] / 3) * s
    fill = (M[:, K0:K1] * 10 ** ((-40 + 40 / (1 + np.exp(-o[..., 1]))) / 10) +
            M[:, KH][:, K0:K1] *
            10 ** ((-60 + 60 / (1 + np.exp(-o[..., 2]))) / 10)) * s
    Y = X.copy()
    Y[:, K0:K1] *= 10 ** (gain / 20)[..., None]
    share = np.abs(X[:, K0:K1]) ** 2 / (P[:, K0:K1, None] + 1e-20)
    phase = np.exp(2j * np.pi * rng.random(fill.shape))[..., None]
    Y[:, K0:K1] += np.sqrt(fill[..., None] * share) * phase
    y = np.fft.irfft(Y, n=N, axis=1) * WIN[None, :, None] / 1.5
    out = np.zeros_like(pad)
    for t in range(len(y)):
        out[t * HOP:t * HOP + N] += y[t]
    sf.write(args.output, out[N:N + len(x)], SR, subtype='FLOAT')


def main():
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest='command', required=True)
    p = sub.add_parser('build')
    p.add_argument('--data', required=True)
    p = sub.add_parser('train')
    p.add_argument('--data', required=True)
    p.add_argument('--val', nargs='*', default=[])
    p.add_argument('--all', action='store_true',
                   help='train on the validation songs too (final model)')
    p.add_argument('--hidden', type=int, default=16)
    p.add_argument('--epochs', type=int, default=10)
    p.add_argument('--model', default='model.pt')
    p = sub.add_parser('export')
    p.add_argument('--model', default='model.pt')
    p = sub.add_parser('apply')
    p.add_argument('--model', default='model.pt')
    p.add_argument('--strength', type=float, default=1.0)
    p.add_argument('input')
    p.add_argument('output')
    args = parser.parse_args()
    {'build': build, 'train': train, 'export': export, 'apply': apply}[
        args.command](args)


if __name__ == '__main__':
    main()
