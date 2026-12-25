#!/usr/bin/env python3
"""Create a separate NT 3.1 Setup INF for the experimental NVX miniport."""
import re
import sys

source, output = sys.argv[1:3]
section = ""
result = []
for line in open(source, encoding="latin-1"):
    stripped = line.strip()
    if stripped.lower() == "[languagessupported]":
        result.extend(("[Files-Tools]\n",
                       "gsp_ga10x = 1,GSP_GA10X.BIN\n",
                       "gsp_tu10x = 1,GSP_TU10X.BIN\n",
                       "uc_ga10x = 1,UC_GA10X.BIN\n",
                       "uc_tu10x = 1,UC_TU10X.BIN\n"))
    if stripped.startswith("[") and stripped.endswith("]"):
        section = stripped[1:-1].lower()
    if section == "options":
        line = re.sub(r"(=\s*)winvbe(\s*,)", r"\1nvxvbe\2", line,
                      flags=re.IGNORECASE)
    elif section == "miniportdrivers":
        line = re.sub(r"^\s*winvbe(\s*=)", r"    nvxvbe\1", line,
                      flags=re.IGNORECASE)
    elif section == "files-displayminiportdrivers":
        line = re.sub(r"^\s*winvbe(\s*=)", r"nvxvbe\1", line,
                      flags=re.IGNORECASE)
    result.append(line)

def section_entries(name):
    current = ""
    entries = {}
    for line in result:
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            current = stripped[1:-1].lower()
        elif current == name and stripped and not stripped.startswith(";"):
            match = re.match(r"([^=]+?)\s*=\s*(.*)$", stripped)
            if match:
                entries[match.group(1).strip().lower()] = match.group(2).strip()
    return entries


options = section_entries("options")
miniports = section_entries("miniportdrivers")
display_dlls = section_entries("files-displaydlls")
display_miniports = section_entries("files-displayminiportdrivers")
if not options or any(not re.match(r"nvxvbe\s*,", value, re.IGNORECASE)
                      for value in options.values()):
    raise SystemExit("NT31 NVX INF options must all reference the nvxvbe miniport")
service = miniports.get("nvxvbe", "").split(",")
if len(service) < 8 or service[4].strip().lower() != "{winvbe}" or \
        not service[6].strip().strip('"').lower().endswith(r"drivers\winvbe.sys"):
    raise SystemExit("NT31 NVX INF service must pair nvxvbe with winvbe.sys and the WINVBE DDI")
if display_dlls.get("winvbe", "").replace(" ", "").lower() != "1,winvbe.dll":
    raise SystemExit("NT31 NVX INF must install the WINVBE CSRSS display DDI")
if display_miniports.get("nvxvbe", "").replace(" ", "").lower() != "1,winvbe.sys":
    raise SystemExit("NT31 NVX INF must install the NVX miniport as winvbe.sys")

with open(output, "w", encoding="latin-1", newline="") as stream:
    stream.writelines(result)
