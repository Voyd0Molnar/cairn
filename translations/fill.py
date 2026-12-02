#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Writes the translations from pl.py into cairn_pl.ts.

Usage, from the project root:
    /usr/lib/qt6/bin/lupdate -no-obsolete -locations none src -ts translations/cairn_pl.ts
    python3 translations/fill.py
Strings missing from pl.py are listed and left unfinished."""
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here))
from pl import PL  # noqa: E402

ts_path = here / "cairn_pl.ts"
tree = ET.parse(ts_path)
root = tree.getroot()
root.set("language", "pl_PL")
missing = []
for context in root.iter("context"):
  ctx_name = context.find("name").text
  for msg in context.iter("message"):
      src = msg.find("source").text
      tr = msg.find("translation")
      if tr is None:
          tr = ET.SubElement(msg, "translation")
      for child in list(tr):
          tr.remove(child)
      tr.text = None
      # "context|text" picks a translation for one context (e.g. a game's status vs. a filter label).
      value = PL.get(f"{ctx_name}|{src}", PL.get(src))
      if value is None:
          missing.append(src)
          tr.set("type", "unfinished")
          continue
      tr.attrib.pop("type", None)
      if msg.get("numerus") == "yes":
          forms = value if isinstance(value, list) else [value] * 3
          for f in forms:
              ET.SubElement(tr, "numerusform").text = f
      else:
          if isinstance(value, list):
              missing.append(src + "  (plural given for a non-plural string)")
              tr.set("type", "unfinished")
              continue
          tr.text = value
ET.indent(tree, space="    ")
tree.write(ts_path, encoding="utf-8", xml_declaration=True)
with open(ts_path, "r+", encoding="utf-8") as f:
    body = f.read().replace("<?xml version='1.0' encoding='utf-8'?>", '<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>', 1)
    f.seek(0)
    f.write(body)
    f.truncate()
print(f"{sum(1 for _ in root.iter('message'))} messages, {len(missing)} missing")
for m in missing:
    print("  missing:", m)
