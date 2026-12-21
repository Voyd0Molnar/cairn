#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Prints the GitHub release notes of a version: what the metainfo says about it, then how
to install and verify the packages. Fails when a file still carries another version."""
import pathlib
import re
import sys
import xml.etree.ElementTree as ET

root = pathlib.Path(__file__).resolve().parent.parent
version = sys.argv[1]


def need(ok, what):
    if not ok:
        sys.exit(f"{what} is not at {version}")


need(f"project(cairn VERSION {version} " in (root / "CMakeLists.txt").read_text(), "CMakeLists.txt")
need(re.search(rf"^pkgver={re.escape(version)}$", (root / "packaging/arch/PKGBUILD").read_text(), re.M), "PKGBUILD")
release = ET.parse(root / "packaging/io.github.re_v0.Cairn.metainfo.xml").find("releases/release")
need(release.get("version") == version, "The newest release in the metainfo")

for part in release.find("description"):
    if part.tag == "p":
        print(" ".join(part.text.split()) + "\n")
    else:
        for item in part:
            print("- " + " ".join(item.text.split()))
        print()
print((root / "packaging/release-notes.md.in").read_text().replace("@VERSION@", version), end="")
