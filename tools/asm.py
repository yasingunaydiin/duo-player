"""Assembles src/bios_huffman.s into src/bios_huffman.inc using Apple/LLVM clang."""
import pathlib, struct, subprocess, tempfile
src = pathlib.Path(__file__).resolve().parent.parent / "src"
with tempfile.TemporaryDirectory() as d:
    obj = pathlib.Path(d) / "a.o"
    subprocess.run(["clang", "--target=armv4t-none-eabi", "-c", str(src / "bios_huffman.s"), "-o", str(obj)], check=True)
    e = obj.read_bytes()
shoff, = struct.unpack_from("<I", e, 32)
size, num, strndx = struct.unpack_from("<HHH", e, 46)
sec = [struct.unpack_from("<10I", e, shoff + i * size) for i in range(num)]
name = lambda s: e[sec[strndx][4] + s[0]:].split(b"\0")[0]
assert not [s for s in sec if s[1] in (4, 9) and s[5]], "unresolved relocations"
text = next(e[s[4]:s[4] + s[5]] for s in sec if name(s) == b".text")
words = struct.unpack("<%dI" % (len(text) // 4), text)
lines = [", ".join("0x%08X" % w for w in words[i:i + 6]) + "," for i in range(0, len(words), 6)]
(src / "bios_huffman.inc").write_text("// Generated from bios_huffman.s by tools/asm.py\n" + "\n".join(lines) + "\n")
print(len(words), "instructions")
