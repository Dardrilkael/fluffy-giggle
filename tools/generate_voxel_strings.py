#!/usr/bin/env python3
"""Generate a compact, allocation-free C++ string table from Android-style XML resources."""
from __future__ import annotations

import argparse
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

PLACEHOLDER = re.compile(r"%(?:\\d+\\$)?[-+#0 ]*(?:\\d+|\\*)?(?:\\.(?:\\d+|\\*))?(?:hh|h|ll|l|z|t|L)?([diuoxXfFeEgGaAcsp])")


def locale_name(directory: str) -> str:
    if directory == "values":
        return "en"
    qualifier = directory.removeprefix("values-")
    parts = qualifier.split("-")
    language = parts[0]
    region = next((part[1:] for part in parts[1:] if part.startswith("r")), "")
    return language + ("_" + region if region else "")


def load_file(path: Path) -> dict[str, str]:
    root = ET.parse(path).getroot()
    if root.tag != "resources":
        raise ValueError(f"{path}: root must be <resources>")
    result: dict[str, str] = {}
    for node in root.findall("string"):
        key = node.attrib.get("name", "")
        if not re.fullmatch(r"[a-z][a-z0-9_]*", key):
            raise ValueError(f"{path}: invalid string name {key!r}")
        if key in result:
            raise ValueError(f"{path}: duplicate string {key!r}")
        result[key] = "".join(node.itertext()).strip()
    return result


def placeholders(value: str) -> list[str]:
    return sorted(PLACEHOLDER.findall(value))


def cpp_literal(value: str) -> str:
    return json.dumps(value, ensure_ascii=False)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--resources", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    files = sorted(args.resources.glob("values*/strings.xml"))
    if not files:
        raise ValueError(f"no values*/strings.xml resources under {args.resources}")
    tables: dict[str, dict[str, str]] = {}
    for path in files:
        locale = locale_name(path.parent.name)
        if not re.fullmatch(r"[a-z]{2,3}(?:_[A-Z]{2})?", locale):
            raise ValueError(f"{path}: unsupported locale qualifier")
        if locale in tables:
            raise ValueError(f"duplicate locale {locale}")
        tables[locale] = load_file(path)

    if "en" not in tables:
        raise ValueError("values/strings.xml is required as the English fallback")
    keys = sorted(tables["en"])
    if not keys:
        raise ValueError("the English string table is empty")
    english = tables["en"]

    for locale, table in tables.items():
        unknown = sorted(set(table) - set(keys))
        if unknown:
            raise ValueError(f"{locale}: strings not present in English: {unknown}")
        for key, translation in table.items():
            if placeholders(translation) != placeholders(english[key]):
                raise ValueError(f"{locale}:{key}: printf placeholders differ from English")
    args.output.parent.mkdir(parents=True, exist_ok=True)

    lines = [
        "#pragma once",
        "// Generated from apps/voxel_game/res. Do not edit by hand.",
        "#include <array>",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace voxel::strings {",
        "enum class Locale : std::uint8_t { " + ", ".join(tables) + " };",
        "enum class Id : std::uint16_t {",
    ]
    for key in keys:
        lines.append(f"  {key},")
    lines += ["  count", "};", f"inline constexpr std::size_t kCount = {len(keys)};", ""]
    for locale, table in tables.items():
        symbol = "k_" + locale.replace("_", "")
        values = [cpp_literal(table.get(key, english[key])) for key in keys]
        lines.append(f"inline constexpr std::array<const char*, kCount> {symbol}{{{{")
        lines.extend(f"    {value}," for value in values)
        lines += ["}};", ""]
        missing = sorted(set(keys) - set(table))
        if missing:
            lines.append(f"// {locale}: {len(missing)} untranslated key(s) use English fallback.")
            lines.append("// Missing: " + ", ".join(missing))
            lines.append("")
    lines += [
        "inline Locale active_locale = Locale::en;",
        "inline void set_locale(Locale locale) noexcept { active_locale = locale; }",
        "inline Locale get_locale() noexcept { return active_locale; }",
        "inline const char* get(Id id) noexcept {",
        "  const auto index = static_cast<std::size_t>(id);",
        "  if (index >= kCount) return \"\";",
        "  switch (active_locale) {",
    ]
    for locale in tables:
        symbol = "k_" + locale.replace("_", "")
        lines.append(f"    case Locale::{locale}: return {symbol}[index];")
    lines += [
        "  }",
        "  return k_en[index];",
        "}",
        "}  // namespace voxel::strings",
        "",
    ]
    args.output.write_text("\\n".join(lines), encoding="utf-8")
    print(f"Generated {len(keys)} strings for {len(tables)} locale(s): {', '.join(tables)}")
    for locale, table in tables.items():
        missing = sorted(set(keys) - set(table))
        if missing:
            print(f"  {locale}: {len(missing)} missing translation(s); English fallback used", file=sys.stderr)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"generate_voxel_strings: {exc}", file=sys.stderr)
        raise SystemExit(1)
