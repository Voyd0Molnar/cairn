#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Writes translations into translations/cairn_<lang>.ts.

Usage, from the project root, after changing strings:
    /usr/lib/qt6/bin/lupdate -no-obsolete -locations none src -ts translations/cairn_pl.ts \\
        translations/cairn_de.ts translations/cairn_ru.ts translations/cairn_da.ts
    python3 translations/fill.py            # every language
    python3 translations/fill.py --list     # rewrite strings.txt, the numbered list of sources

Polish comes from pl.py (keyed by the English text). The others come from
<lang>.txt: "<number>\\t<text>" lines numbered as in strings.txt, plural forms
separated by " ‖ ", "\\n" for a line break. Strings missing are listed and left
unfinished; placeholders (%1, %n) and HTML tags must match the English."""
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here))
from pl import PL  # noqa: E402

LANGS = {"pl": ("pl_PL", 3), "de": ("de_DE", 2), "ru": ("ru_RU", 3), "da": ("da_DK", 2)}


def messages(root):
    for context in root.iter("context"):
        name = context.find("name").text
        for msg in context.iter("message"):
            yield name, msg


def key_of(ctx, src):
    return f"{ctx}|{src}" if f"{ctx}|{src}" in PL else src


def write_list():
    # The numbered files follow strings.txt: carry each translation over to its new number.
    old = {}
    if (here / "strings.txt").exists():
        for line in (here / "strings.txt").read_text(encoding="utf-8").splitlines():
            i, _, k = line.split("\t", 2)
            old[i] = k
    kept = {}
    for lang in LANGS:
        f = here / f"{lang}.txt"
        if lang != "pl" and f.exists():
            kept[lang] = {}
            for line in f.read_text(encoding="utf-8").splitlines():
                if line.strip():
                    i, text = line.split("\t", 1)
                    if i in old:
                        kept[lang][old[i]] = text
    root = ET.parse(here / "cairn_pl.ts").getroot()
    seen, out = set(), []
    for ctx, msg in messages(root):
        k = key_of(ctx, msg.find("source").text)
        if k not in seen:
            seen.add(k)
            out.append((k, msg.get("numerus") == "yes"))
    with open(here / "strings.txt", "w", encoding="utf-8") as f:
        for i, (k, plural) in enumerate(out):
            f.write(f"{i}\t{'P' if plural else '-'}\t{k.replace(chr(10), chr(92) + 'n')}\n")
    print(f"strings.txt: {len(out)} strings")
    for lang, texts in kept.items():
        lines, new = [], 0
        for i, (k, _) in enumerate(out):
            esc = k.replace(chr(10), chr(92) + "n")
            if esc in texts:
                lines.append(f"{i}\t{texts[esc]}")
            else:
                new += 1
        (here / f"{lang}.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        print(f"{lang}.txt: renumbered, {new} new string(s) to translate")


def table(lang):
    if lang == "pl":
        return PL
    keys = {}
    for line in (here / "strings.txt").read_text(encoding="utf-8").splitlines():
        i, _, k = line.split("\t", 2)
        keys[int(i)] = k.replace("\\n", "\n")
    out = {}
    for line in (here / f"{lang}.txt").read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        i, text = line.split("\t", 1)
        text = text.replace("\\n", "\n")
        forms = text.split(" ‖ ")
        out[keys[int(i)]] = forms if len(forms) > 1 else text
    return out


TOKENS = re.compile(r"%[0-9n]|</?[a-zA-Z][^>]*>")


def check(src, value):
    want = sorted(TOKENS.findall(src))
    for v in value if isinstance(value, list) else [value]:
        if sorted(TOKENS.findall(v)) != want:
            return f"placeholders/tags differ: {v!r}"
    return None


def fill(lang):
    code, nforms = LANGS[lang]
    t = table(lang)
    ts_path = here / f"cairn_{lang}.ts"
    tree = ET.parse(ts_path)
    root = tree.getroot()
    root.set("language", code)
    missing, bad = [], []
    for ctx, msg in messages(root):
        src = msg.find("source").text
        tr = msg.find("translation")
        if tr is None:
            tr = ET.SubElement(msg, "translation")
        for child in list(tr):
            tr.remove(child)
        tr.text = None
        # "context|text" picks a translation for one context (e.g. a game's status vs. a filter label).
        value = t.get(f"{ctx}|{src}", t.get(src))
        problem = None if value is None else check(src, value)
        if value is None or problem:
            (bad if problem else missing).append(problem or src)
            tr.set("type", "unfinished")
            continue
        tr.attrib.pop("type", None)
        if msg.get("numerus") == "yes":
            forms = value if isinstance(value, list) else [value] * nforms
            if len(forms) != nforms:
                bad.append(f"{len(forms)} plural forms, {nforms} wanted: {src!r}")
                tr.set("type", "unfinished")
                continue
            for f in forms:
                ET.SubElement(tr, "numerusform").text = f
        elif isinstance(value, list):
            bad.append(f"plural given for a non-plural string: {src!r}")
            tr.set("type", "unfinished")
        else:
            tr.text = value
    ET.indent(tree, space="    ")
    tree.write(ts_path, encoding="utf-8", xml_declaration=True)
    body = ts_path.read_text(encoding="utf-8").replace(
        "<?xml version='1.0' encoding='utf-8'?>", '<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>', 1)
    ts_path.write_text(body, encoding="utf-8")
    total = sum(1 for _ in root.iter("message"))
    print(f"{lang}: {total} messages, {len(missing)} missing, {len(bad)} wrong")
    for m in missing:
        print("  missing:", m.replace("\n", "\\n"))
    for b in bad:
        print("  wrong:", b.replace("\n", "\\n"))
    return not missing and not bad


if __name__ == "__main__":
    if "--list" in sys.argv:
        write_list()
        sys.exit(0)
    langs = [a for a in sys.argv[1:] if a in LANGS] or list(LANGS)
    ok = all([fill(lang) for lang in langs])
    sys.exit(0 if ok else 1)
