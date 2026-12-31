#!/usr/bin/env python3
"""Writes check-state.bin, the kit the check plays: the original's fixture of a saved project with one slice, on key 36, with a
sound made here in place of the sample that isn't there, stored as module.cpp stores samples."""
import hashlib, io, math, pathlib, struct, wave

folder = pathlib.Path(__file__).parent
rate = 24000
frames = b"".join(struct.pack("<h", round(9000 * sum(math.sin(2 * math.pi * hz * i / rate) for hz in (110, 220.5, 331)) / 3))
                  for i in range(2 * rate))
sound = io.BytesIO()
with wave.open(sound, "wb") as file:
    file.setparams((1, 2, rate, 0, "NONE", None))
    file.writeframes(frames)
sound = sound.getvalue()

path = hashlib.md5(sound).hexdigest() + "/Sound.wav"
state = (folder / "../tests/fixtures/state-v24-ext8.bin").read_bytes()
state = state.replace(b"/fixtures/sample-1.wav\0", f"/kit/{path}\0".encode()).replace(b"sample-1.wav\0", b"Sound.wav\0")
files = path.encode() + b"\0" + struct.pack("<i", len(sound)) + sound
(folder / "check-state.bin").write_bytes(state + files + struct.pack("<i", len(files)) + b"INTERSECT kit 01")
