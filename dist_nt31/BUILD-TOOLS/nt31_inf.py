#!/usr/bin/env python3
"""Remove optional OpenGL helper binaries from the NT 3.1 OEM setup INF."""
import sys

source, output = sys.argv[1:3]
lines = open(source, encoding="latin-1").readlines()
result = []
skip = False
for line in lines:
    stripped = line.strip()
    if stripped.startswith("[") and stripped.endswith("]"):
        skip = stripped.lower() == "[files-tools]"
    if not skip:
        result.append(line)
with open(output, "w", encoding="latin-1", newline="") as stream:
    stream.writelines(result)
