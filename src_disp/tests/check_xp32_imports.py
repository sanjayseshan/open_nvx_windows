#!/usr/bin/env python3
"""Reject DLL imports outside the XP/Windows 2000 x86 display ABI."""
import re
import subprocess
import sys

output = subprocess.check_output(['i686-w64-mingw32-objdump', '-p', sys.argv[1]], text=True)
imports = {name.lower() for name in re.findall(r'DLL Name:\s+(\S+)', output)}
nt4 = len(sys.argv) > 2 and sys.argv[2] == '--nt4'
win2000 = len(sys.argv) > 2 and sys.argv[2] == '--win2000'
expected = ({'win32k.sys'} if nt4 or not win2000 else
            {'win32k.sys', 'ntoskrnl.exe'})
if imports != expected:
    sys.exit(f'x86 display DLL imports must be {sorted(expected)}; got {sorted(imports)}')
if win2000:
    names = set(re.findall(r'^\s+[0-9a-f]+\s+\d+\s+(\w+)\s*$', output, re.M))
    xp_only = {'EngGetCurrentProcessId', 'EngWaitForSingleObject',
               'EngCreateEvent', 'EngDeleteEvent', 'EngSetEvent', 'EngClearEvent'}
    bad = sorted(names & xp_only)
    if bad:
        sys.exit(f'Windows 2000 x86 display DLL imports XP-only WIN32K.SYS functions: {bad}')
label = 'NT4' if nt4 else ('Windows 2000' if win2000 else 'XP')
print(label + ' x86 display import check passed.')
