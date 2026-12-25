#!/usr/bin/env python3
"""Reject WIN32K.SYS imports that do not exist in the NT 4.0 kernel."""
import re
import subprocess
import sys

NT5_ONLY = {'EngAlphaBlend', 'EngTransparentBlt', 'EngGradientFill',
            'EngStretchBltROP', 'EngFindImageProcAddress', 'EngLoadImage',
            'EngPlgBlt', 'EngGetCurrentProcessId', 'EngClearEvent',
            'EngCreateEvent', 'EngDeleteEvent', 'EngSetEvent',
            'EngWaitForSingleObject'}
output = subprocess.check_output(['i686-w64-mingw32-objdump', '-p', sys.argv[1]], text=True)
names = set(re.findall(r'^\s+[0-9a-f]+\s+\d+\s+(\w+)\s*$', output, re.M))
bad = sorted(names & NT5_ONLY)
if bad:
    sys.exit(f'NT4 display DLL imports NT 5.x-only WIN32K.SYS functions: {bad}')
print('NT4 display import check passed (no NT 5.x-only imports).')
