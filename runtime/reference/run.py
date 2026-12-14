"""Runs a Ruby file in the real RGSS3 engine, with graphics, and prints what it wrote to out.txt.

    python run.py <folder with RGSS301.dll> <script.rb>

Windows only. The engine is in every VX Ace game (System/RGSS301.dll); it isn't included here. It runs in an
off-screen window, from a temporary folder."""
import os, shutil, struct, subprocess, sys, tempfile, zlib

def number(v):
    if v == 0: return b'\0'
    if 0 < v < 123: return bytes([v + 5])
    b = v.to_bytes((v.bit_length() + 7) // 8, 'little')
    return bytes([len(b)]) + b

def string(b): return b'"' + number(len(b)) + b

here = os.path.dirname(os.path.abspath(__file__))
dll, script = os.path.join(sys.argv[1], 'RGSS301.dll'), open(sys.argv[2], 'rb').read()
code = (b"# coding: utf-8\nbegin\n" + script + b"\nrescue Exception\nFile.open('out.txt','ab'){|f| "
        b"f.write(\"#{$!.class} #{$!.message} #{$!.backtrace.first(5)}\\n\")}\nend\nexit\n")
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
    shutil.copy(dll, d)
    shutil.copy(os.path.join(here, 'run.ps1'), d)
    os.mkdir(os.path.join(d, 'Data'))
    # Scripts.rvdata2: Marshal 4.8 of [[1, "main", deflated code]]
    with open(os.path.join(d, 'Data', 'Scripts.rvdata2'), 'wb') as f:
        f.write(b'\x04\x08[' + number(1) + b'[' + number(3) + b'i' + number(1) + string(b'main') + string(zlib.compress(code)))
    with open(os.path.join(d, 'Game.ini'), 'w') as f:
        f.write('[Game]\nRTP=\nLibrary=RGSS301.dll\nScripts=Data\\Scripts.rvdata2\nTitle=reference\n')
    # The DLL is 32-bit, so it needs the 32-bit PowerShell.
    shell = os.path.join(os.environ['SystemRoot'], 'SysWOW64', 'WindowsPowerShell', 'v1.0', 'powershell.exe')
    subprocess.run([shell, '-STA', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', os.path.join(d, 'run.ps1')], timeout=300,
                   stdout=subprocess.DEVNULL)
    out = os.path.join(d, 'out.txt')
    sys.stdout.buffer.write(open(out, 'rb').read() if os.path.exists(out) else b'no out.txt: the engine stopped early\n')
