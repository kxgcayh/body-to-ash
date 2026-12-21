"""Generate the original mono PCM fire loop and ash collapse sound."""

import math
from pathlib import Path
import random
import struct
import sys
import wave


RATE = 44100


def fire_loop(rng):
    samples = [0.0] * (RATE * 6)
    for _ in range(230):
        start = rng.randrange(len(samples))
        length = rng.randrange(RATE // 250, RATE // 20)
        strength = rng.uniform(0.02, 0.13)
        for offset in range(length):
            age = offset / length
            envelope = min(age * 32, 1.0) * (1.0 - age) ** 3
            samples[(start + offset) % len(samples)] += strength * envelope * rng.uniform(-1, 1)

    # Integer cycles keep the underlying noise bed continuous across the loop seam.
    frequencies = [(rng.randrange(110, 3200), rng.random() * math.tau) for _ in range(12)]
    for index, sample in enumerate(samples):
        phase = index * math.tau / len(samples)
        hiss = sum(math.sin(cycles * phase + offset) for cycles, offset in frequencies)
        samples[index] = sample + 0.003 * hiss
    return samples


def collapse(rng):
    samples = []
    low = 0.0
    for index in range(RATE * 3 // 5):
        seconds = index / RATE
        white = rng.uniform(-1, 1)
        low = 0.93 * low + 0.07 * white
        attack = min(seconds * 220, 1.0)
        tail = (1.0 - seconds / 0.6) ** 6
        samples.append(attack * tail * (0.48 * low + 0.07 * white))
    return samples


def write_wave(path, samples):
    pcm = bytearray()
    for sample in samples:
        pcm.extend(struct.pack("<h", round(max(-1, min(1, sample)) * 32767)))
    with wave.open(str(path), "wb") as output:
        output.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        output.writeframes(pcm)


if __name__ == "__main__":
    folder = Path(sys.argv[1])
    folder.mkdir(parents=True, exist_ok=True)
    randomizer = random.Random(30104)
    write_wave(folder / "CremationLoop.wav", fire_loop(randomizer))
    write_wave(folder / "AshCollapse.wav", collapse(randomizer))
