#!/usr/bin/env python3
"""English plural forms for CAIRN.

The source texts write plurals as "game(s)"; English needs a .ts with numerus
forms so "1 game" and "58 games" read right. This script fills cairn_en.ts.

Refresh after changing strings:
    /usr/lib/qt6/bin/lupdate -no-obsolete -locations none -pluralonly \
        -source-language en -target-language en src -ts translations/cairn_en.ts
    python3 translations/en_plurals.py
"""
import re
import sys
from pathlib import Path

TS = Path(__file__).with_name("cairn_en.ts")

# Where the rest of the sentence changes too (verbs, pronouns). Keys and values are
# as they stand in the .ts, i.e. XML-escaped; the value is the singular form.
SINGULAR = {
    "%n item(s) were left as they are.": "%n item was left as it is.",
    "%n entries could not be read": "%n entry could not be read",
    "%n of them have never been backed up.": "%n of them has never been backed up.",
    "%n special file(s) (sockets, pipes) were skipped.": "%n special file (a socket or pipe) was skipped.",
    "%n recorded log(s) are older than that (%1) and will be deleted for good now. Go ahead?":
        "%n recorded log is older than that (%1) and will be deleted for good now. Go ahead?",
    "%n game(s) you played are not named in Steam&apos;s files any more (shown by AppID).":
        "%n game you played is not named in Steam&apos;s files any more (shown by AppID).",
    "Take %n problem(s) off the list? They stay away after a rescan until you bring them back; nothing on disk changes.":
        "Take %n problem off the list? It stays away after a rescan until you bring it back; nothing on disk changes.",
    "Move %n item(s) to the trash? You can restore them from there.":
        "Move %n item to the trash? You can restore it from there.",
    "Steam also lists %n library folder(s) that cannot be reached. If those disks are gone for good, remove them in Steam → Settings → Storage.":
        "Steam also lists %n library folder that cannot be reached. If that disk is gone for good, remove it in Steam → Settings → Storage.",
    "&lt;b&gt;Steam is running.&lt;/b&gt; %n second copy(ies) of games (%1) go together with their old manifest, which Steam would write back. Close Steam (Steam → Exit), then check again.":
        "&lt;b&gt;Steam is running.&lt;/b&gt; %n second copy of a game (%1) goes together with its old manifest, which Steam would write back. Close Steam (Steam → Exit), then check again.",
}
PLURAL = {
    "%n entries could not be read": "%n entries could not be read",
}


def singular(s: str) -> str:
    if s in SINGULAR:
        return SINGULAR[s]
    return re.sub(r"\((?:s|es|ies)\)", "", s)


def plural(s: str) -> str:
    if s in PLURAL:
        return PLURAL[s]
    s = re.sub(r"y\(ies\)", "ies", s)
    return re.sub(r"\((s|es)\)", r"\1", s)


def main() -> int:
    text = TS.read_text(encoding="utf-8")
    msg = re.compile(r"(<message numerus=\"yes\">\s*<source>(.*?)</source>\s*)<translation[^>]*>.*?</translation>", re.S)

    def fill(m: re.Match) -> str:
        src = m.group(2)
        one, many = singular(src), plural(src)
        return (f"{m.group(1)}<translation>\n            <numerusform>{one}</numerusform>\n"
                f"            <numerusform>{many}</numerusform>\n        </translation>")

    out, n = msg.subn(fill, text)
    TS.write_text(out, encoding="utf-8")
    left = [k for k in SINGULAR if f"<source>{k}</source>" not in out]
    for k in left:
        print("not in the .ts any more:", k, file=sys.stderr)
    print(f"{n} plural message(s) filled")
    return 0


if __name__ == "__main__":
    sys.exit(main())
