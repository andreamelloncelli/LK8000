#!/usr/bin/env python3
# Checks the Android backup and device-transfer rules: no Soar Studio private file (token, server, sync state)
# may leave the phone, so a new phone pairs on its own. Run from anywhere: python3 Scripts/tests/check_backup_rules.py
import pathlib
import re
import sys
import xml.etree.ElementTree as ET

ROOT = pathlib.Path(__file__).resolve().parents[2]
RULES = ROOT / "android-studio/app/src/main/res/xml"
SOURCES = ROOT / "Common/Source/SoarSync"


def private_files():
    """Names passed to PrivatePath in SoarSync: they live in the app-internal folder (backup domain "file")."""
    names = set()
    for source in SOURCES.glob("*.cpp"):
        names.update(re.findall(r'PrivatePath(?:Impl)?\("(soarsync-[^"]+)"\)', source.read_text()))
    return sorted(names)


def covers(rule_path, name):
    path = rule_path.strip("/")
    return path in (".", "") or name == path or name.startswith(path + "/")


def leaves_phone(section, name):
    """Android semantics: no <include> means everything is included; an <exclude> always wins."""
    rules = [(r.tag, r.get("path", ".")) for r in section if r.get("domain") == "file"]
    has_include = any(rule.tag == "include" for rule in section)
    included = not has_include or any(tag == "include" and covers(p, name) for tag, p in rules)
    excluded = any(tag == "exclude" and covers(p, name) for tag, p in rules)
    return included and not excluded


def sections():
    extraction = ET.parse(RULES / "data_extraction_rules.xml").getroot()
    for tag in ("cloud-backup", "device-transfer"):
        for section in extraction.iter(tag):
            yield "data_extraction_rules.xml " + tag, section
    yield "backup_rules.xml", ET.parse(RULES / "backup_rules.xml").getroot()


def main():
    names = private_files()
    if "soarsync-link.json" not in names:
        print("FAIL: the token file name was not found in the SoarSync sources")
        return 1
    failures = [f"{where}: {name} would leave the phone"
                for where, section in sections() for name in names if leaves_phone(section, name)]
    for failure in failures:
        print("FAIL:", failure)
    print(f"{len(names)} private files checked, {len(failures)} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
