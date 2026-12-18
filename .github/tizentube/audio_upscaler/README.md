# Audio upscaler (neural network)

`upscaler.py` trains the small network of `AudioUpscaler`
(`starboard/shared/starboard/player/filter/audio_upscaler.cc`) and exports its
weights to `audio_upscaler_model.inc`.

## What it does

YouTube's Opus and AAC streams leave the treble of music "hollow": above
about 5 kHz the spectrum between partials is emptied and comes back in patches
from frame to frame (the metallic, robotic sound), and everything above
16-20 kHz is cut. Per STFT bin (1024 points at 48 kHz, hop 256), a 10-16-16-3
perceptron predicts a gain, noise to fill holes (relative to the
neighbourhood) and noise to rebuild the cut treble (relative to the octave
below). 499 weights; about 2 % of one x86 core in C++ at -O2.

## Data

One folder per song, all 48 kHz WAV, sample-aligned:

    data/<song>/hires.wav      the master (also used as an input, so that
                               clean audio is left nearly alone)
    data/<song>/<name>.wav     lossy versions: YouTube downloads, and
                               ffmpeg encodes (libopus 64/96/128k, aac 128k)

The model in the tree was trained on 7 songs supplied by the project owner
(not in the repository): hi-res FLAC masters, their YouTube downloads (MP3
128 and 192 kb/s transcodes of YouTube's Opus stream) and libopus/aac encodes.

## Measurements

Two songs kept out of training, 30 s each, mean |dB| error of the 2-20 kHz
STFT bins against the master (lower is better); NMR is a simple noise-to-mask
ratio (dB):

| input        | error before | after (medium) | NMR before | after |
|--------------|-------------:|---------------:|-----------:|------:|
| YouTube 192k |         4.98 |           3.37 |       3.60 |  3.44 |
| YouTube 128k |         8.46 |           4.93 |       5.27 |  5.17 |
| AAC 128k     |         5.63 |           3.36 |       4.08 |  4.03 |
| Opus 128k    |         2.80 |           2.64 |       2.59 |  2.37 |
| master       |         0.00 |           0.50 |          - |     - |

With the treble restoration (+2) after the upscaler, YouTube 128k goes to 4.31
and 192k to 3.31.

## Steps

    pip install numpy scipy soundfile torch
    ./upscaler.py build --data data
    ./upscaler.py train --data data --val song6 song7 --model check.pt
    ./upscaler.py train --data data --all --model model.pt
    ./upscaler.py export --model model.pt > \
        ../../../starboard/shared/starboard/player/filter/audio_upscaler_model.inc
    ./upscaler.py apply --model model.pt in.wav out.wav   # to listen

The features in `features()` must stay identical to `AudioUpscaler::RunFrame()`.
