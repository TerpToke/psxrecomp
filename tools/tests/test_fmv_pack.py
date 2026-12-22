"""psxrecomp-fmv on a synthetic disc: no retail data is involved.

The disc holds FMV/ONE.STR (BS version 2) and FMV/TWO.STR (version 3) with the
same pictures, interleaved with XA sound sectors. Checks what `list` reports and
the pack `test-pack` writes: frame sectors, stream range, signatures of known
pictures, and that an incomplete frame is left out.
"""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

W, H, BLOCKS = 32, 32, 4 * 6
SHADES = [-400, -200, 0, 120, 300, 440]      # luma DC per frame
BROKEN = 3                                   # this frame loses its second sector


class Bits:
    def __init__(self):
        self.s = ""

    def put(self, value, n):
        self.s += format(value & ((1 << n) - 1), f"0{n}b")

    def data(self):
        s = self.s + "0" * (-len(self.s) % 16)
        return b"".join(struct.pack("<H", int(s[i:i + 16], 2)) for i in range(0, len(s), 16))


def dc_v3(bits, luma, diff):
    size = abs(diff).bit_length()
    prefix = (["100", "00", "01", "101", "110", "1110", "11110", "111110", "1111110"] if luma else
              ["00", "01", "10", "110", "1110", "11110", "111110", "1111110", "11111110"])[size]
    bits.s += prefix
    if size:
        bits.put(diff if diff > 0 else diff + (1 << size) - 1, size)


def bitstream(version, shade):
    bits, last = Bits(), [0, 0, 0]
    for i in range(BLOCKS):
        kind = min(i % 6, 2)
        dc = shade if kind == 2 else 0
        if version == 3:
            dc_v3(bits, kind == 2, (dc - last[kind]) // 4)
            last[kind] = dc
        else:
            bits.put(dc, 10)
        if kind == 2:
            bits.s += "11" + "0"                              # run 0, level +1
            bits.s += "11" + "1"                              # run 0, level -1
            bits.s += "000001" + format(3, "06b") + format(1023, "010b")   # escape: run 3, -1
        bits.s += "10"
    body = bits.data()
    return struct.pack("<HHHH", 0, 0x3800, 1, version) + body


def raw(lba, data, form2=False):
    sub = bytes([1, 0, 0x64 if form2 else 0x08, 0]) * 2
    m, r = divmod(lba + 150, 4500)
    s, f = divmod(r, 75)
    bcd = lambda v: v // 10 << 4 | v % 10
    head = b"\0" + b"\xff" * 10 + b"\0" + bytes([bcd(m), bcd(s), bcd(f), 2])
    return (head + sub + data).ljust(2352, b"\0")


def both(v):
    return struct.pack("<I", v) + struct.pack(">I", v)


def record(name, lba, size, directory):
    r = bytearray(33) + name + (b"" if len(name) % 2 else b"\0")
    r[0] = len(r)
    r[2:10], r[10:18] = both(lba), both(size)
    r[25], r[32] = 2 if directory else 0, len(name)
    r[28:32] = struct.pack("<HH", 1, 1)[:2] + struct.pack(">H", 1)
    return bytes(r)


def movie(version):
    """[(data, form2)], and the sector offset each frame starts at."""
    sectors, starts = [], []
    for i, shade in enumerate(SHADES):
        bs = bitstream(version, shade).ljust(3000, b"\0")
        starts.append(len(sectors))
        for chunk in range(2):
            if i == BROKEN and chunk:
                sectors.append((b"\0" * 2048, False))
                continue
            head = struct.pack("<HHHHIIHH", 0x160, 0x8001, chunk, 2, i + 1, 3000, W, H).ljust(32, b"\0")
            sectors.append(((head + bs[chunk * 2016:(chunk + 1) * 2016]).ljust(2048, b"\0"), False))
        sectors.append((b"\x55" * 2324, True))
    return sectors, starts


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tool", required=True)
    tool = ap.parse_args().tool
    one, starts = movie(2)
    two, _ = movie(3)
    lba1, lba2 = 30, 30 + len(one)
    disc = {i: (b"\0" * 2048, False) for i in range(30)}
    root = (record(b"\0", 20, 2048, True) + record(b"\1", 20, 2048, True) + record(b"FMV", 21, 2048, True))
    fmv = (record(b"\0", 21, 2048, True) + record(b"\1", 20, 2048, True) +
           record(b"ONE.STR;1", lba1, len(one) * 2048, False) + record(b"TWO.STR;1", lba2, len(two) * 2048, False))
    pvd = bytearray(2048)
    pvd[0:7] = b"\1CD001\1"
    pvd[40:72] = b"SYNTHETIC".ljust(32)
    pvd[80:88] = both(lba2 + len(two))
    pvd[156:190] = record(b"\0", 20, 2048, True)
    disc[16] = (bytes(pvd), False)
    disc[17] = (b"\xffCD001\1".ljust(2048, b"\0"), False)
    disc[20], disc[21] = (root.ljust(2048, b"\0"), False), (fmv.ljust(2048, b"\0"), False)
    for i, s in enumerate(one + two):
        disc[lba1 + i] = s
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / "d.bin").write_bytes(b"".join(raw(i, *disc[i]) for i in sorted(disc)))
        (tmp / "d.cue").write_text('FILE "d.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')

        def run(*args):
            r = subprocess.run([tool, *map(str, args)], capture_output=True, text=True)
            return r.returncode, r.stdout + r.stderr

        code, text = run("list", "--disc", tmp / "d.cue")
        assert code == 1 and "2 movies, 10 frames" in text, text      # the broken frames are reported
        assert "BS v2" in text and "BS v3" in text and text.count("1 incomplete frames") == 2, text
        assert "decode" not in text and "bad" not in text, text
        code, text = run("test-pack", "--disc", tmp / "d.cue", "--out", tmp / "none", "--movie", "NOPE")
        assert code == 1 and not (tmp / "none").exists(), text
        code, text = run("test-pack", "--disc", tmp / "d.cue", "--out", tmp / "pack", "--all")
        assert code == 0, text
        assert (tmp / "pack/liste.txt").read_bytes() == b"ONE\nTWO\n"
        kept = [i for i in range(len(SHADES)) if i != BROKEN]
        signatures = []
        for name, lba, length in (("ONE", lba1, len(one)), ("TWO", lba2, len(two))):
            b = (tmp / "pack" / name / "index.bin").read_bytes()
            magic, frames, sw, sh, sub, num, den, w, h, dw, dh, ox, oy, lo, hi = struct.unpack_from("<8s10I4i", b)
            assert (magic, frames, sub, w, h, ox, oy) == (b"FMVHD003", len(kept), 1, W, H, -1, -1)
            assert (lo, hi) == (lba, lba + length - 1)
            sigs, table = b[64:64 + frames * sw * sh], b[64 + frames * sw * sh:]
            assert list(struct.unpack(f"<{frames}i", table)) == [lba + starts[i] for i in kept]
            for k, i in enumerate(kept):
                s = sigs[k * sw * sh:(k + 1) * sw * sh]
                level = min(31, (max(0, 128 + SHADES[i] // 4) + 4) >> 3)     # as the MDEC rounds to 5 bits
                mean, want = sum(s) / len(s), level << 3 | level >> 2
                assert abs(mean - want) < 6, (name, i, mean, want)
            signatures.append(sigs)
            pngs = sorted(p.name for p in (tmp / "pack" / name / "frames").iterdir())
            assert pngs == [f"{k:06d}.png" for k in range(frames)]
            ihdr = (tmp / "pack" / name / "frames/000000.png").read_bytes()[16:24]
            assert struct.unpack(">II", ihdr) == (W * 2, H * 2)
        assert signatures[0] == signatures[1], "both bitstream versions decode to the same pictures"
        code, text = run("test-pack", "--disc", tmp / "d.cue", "--out", tmp / "pack", "--all")
        assert code == 1 and "not empty" in text, text
        code, text = run("export", "--disc", tmp / "d.cue", "--out", tmp / "raw", "--movie", "two", "--every", 2)
        assert code == 0, text
        files = sorted((tmp / "raw/TWO").iterdir())
        assert [p.name for p in files] == ["000000.png", "000002.png", "000004.png"], files
        for p, i in zip(files, kept[::2]):
            b = p.read_bytes()
            assert struct.unpack(">II", b[16:24]) == (W, H)
            raw_rows = b[41 + 2 + 5:]                            # one stored block after the zlib header
            px = b"".join(raw_rows[y * (W * 3 + 1) + 1:(y + 1) * (W * 3 + 1)] for y in range(H))
            mean, want = sum(px) / len(px), max(0, min(255, 128 + SHADES[i] / 4))
            assert len(px) == W * H * 3 and abs(mean - want) < 4, (p.name, mean, want)
        # An upscaled pack: the same index as the test pack, with the given files.
        code, text = run("export", "--disc", tmp / "d.cue", "--out", tmp / "up", "--all")
        assert code == 0, text
        (tmp / "up/ONE/000002.png").rename(tmp / "up/ONE/000002.jpg")
        args = ("pack", "--disc", tmp / "d.cue", "--frames", tmp / "up", "--all", "--out")
        code, text = run(*args, tmp / "hd")
        assert code == 0, text
        assert (tmp / "hd/ONE/index.bin").read_bytes() == (tmp / "pack/ONE/index.bin").read_bytes()
        assert ((tmp / "hd/ONE/frames/000002.jpg").read_bytes() == (tmp / "up/ONE/000002.jpg").read_bytes())
        assert len(list((tmp / "hd/TWO/frames").iterdir())) == len(kept)
        (tmp / "up/ONE/000001.png").unlink()
        code, text = run(*args, tmp / "hd2")
        assert code == 1 and "000001" in text and not (tmp / "hd2/liste.txt").exists(), text
    print("PASS psxrecomp-fmv")


if __name__ == "__main__":
    main()
