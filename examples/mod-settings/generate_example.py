"""Prepare a local settings example from files you already have."""

import argparse
from pathlib import Path
import re
import xml.etree.ElementTree as ET


def prepare_population(source):
    text = source.decode("utf-8-sig")
    if "<!DOCTYPE" in text:
        raise ValueError("Expected the June 2024 rules.xml without a DTD")
    root = ET.fromstring(text)
    constants = root.find("CONSTANTS")
    categories = root.findall("CATEGORIES[@id='poplimits']/CATEGORY")
    if root.tag != "ROOT" or constants is None or len(categories) != 6:
        raise ValueError("Expected the June 2024 population rules and six population choices")
    table = constants.find("POP_CAP")
    maximum = constants.find("MAX_POP_LIMIT")
    last_data = categories[-1].findtext("DATA", "").strip()
    if (table is None or table.get("entry7", "").split()[:1] != ["200"]
            or maximum is None or maximum.get("value", "").split()[:1] != ["300"]
            or categories[-1].get("name", "").strip() != "200" or last_data != "200"):
        raise ValueError("Expected the June 2024 200-population choice and original progression")
    return "Data/rules.xml", source


def prepare_auto_ages(source):
    # Work in bytes to preserve the script's encoding and original author credits.
    assignment = re.compile(rb"(?m)^([ \t]*)static int minutes_per_age = 10;[ \t]*(//[^\r\n]*)?(\r?\n)")
    matches = list(assignment.finditer(source))
    if len(matches) != 1:
        raise ValueError("Expected one static int minutes_per_age = 10; declaration")

    def mark(match):
        indent, comment, newline = match.groups()
        explanation = indent + comment + newline if comment else b""
        return explanation + indent + b"static int minutes_per_age = 10; // @ron-setting minutes_per_age" + newline

    return "scenario/Scripts/Auto_Ages_10_Min/Auto_Ages_10_Min.bhs", assignment.sub(mark, source, count=1)


def info(name, relative, size):
    parts = relative.split("/")
    directories = [
        f'    <FILE path="{chr(92).join(parts[:index])}" size="0" directory="1"/>'
        for index in range(1, len(parts))
    ]
    content = "\r\n".join(directories)
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\r\n'
        '<ROOT>\r\n'
        f'  <INFO name="{name}" description="RONModBase settings example" version="1.0.0"/>\r\n'
        f'  <FILES size="{size}" complete="1">\r\n'
        f'{content}\r\n'
        f'    <FILE path="{chr(92).join(parts)}" size="{size}" directory="0"/>\r\n'
        '  </FILES>\r\n'
        '</ROOT>\r\n'
    ).encode("ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("example", choices=("population", "auto-ages"))
    parser.add_argument("original", type=Path)
    parser.add_argument("output", type=Path, help="New local mod directory")
    args = parser.parse_args()
    transform, label, manifest = {
        "population": (prepare_population, "Population Settings", "population.xml"),
        "auto-ages": (prepare_auto_ages, "Auto Ages Settings", "auto-ages-settings.xml"),
    }[args.example]

    try:
        relative, content = transform(args.original.read_bytes())
        definition = Path(__file__).with_name(manifest).read_bytes()
        args.output.mkdir()
        asset = args.output / relative
        asset.parent.mkdir(parents=True)
        asset.write_bytes(content)
        (args.output / "ronmodbase-settings.xml").write_bytes(definition)
        (args.output / "info.xml").write_bytes(info(label, relative, len(content)))
    except (OSError, ValueError, ET.ParseError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
