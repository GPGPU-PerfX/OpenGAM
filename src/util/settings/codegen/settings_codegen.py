#!/usr/bin/env python3
# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Generate OpenGAM process-settings sources from settings.json.

import argparse
import json
import os
import sys


COPYRIGHT = """\
/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Generated from src/util/settings/codegen/settings.json. Do not edit.
 */
"""


def cpp_string(value):
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def cpp_bool(value):
    return "true" if value else "false"


def cpp_uint64(value):
    return f"{int(value)}ULL"


def field_type(setting):
    setting_type = setting["Type"]
    if setting_type in ("path", "string"):
        return "char"
    if setting_type == "bool":
        return "bool"
    if setting_type == "int32":
        return "int"
    if setting_type == "uint64":
        return "std::uint64_t"
    raise ValueError(f"unsupported type {setting_type} for {setting['Name']}")


def source_field(setting):
    return setting["Field"] + "Source"


def constant_default_name(setting):
    prefix = setting.get("ConstantPrefix")
    if prefix is None:
        return None
    if prefix == "DeviceMemorySize":
        return "kDefaultDeviceMemorySize"
    if prefix == "Bar1Size":
        return "kDefaultBar1Size"
    if prefix == "Bar2Size":
        return "kDefaultBar2Size"
    return "kDefault" + prefix


def constant_min_name(setting):
    prefix = setting.get("ConstantPrefix")
    if prefix is None or "Min" not in setting:
        return None
    if prefix == "DeviceMemorySize":
        return "kMinDeviceMemorySize"
    if prefix in ("Bar1Size", "Bar2Size"):
        return "kMinBarSize"
    return "kMin" + prefix if prefix.endswith("Count") or prefix.endswith("PerGpc") or prefix.endswith("PerTpc") else "kMin" + prefix


def constant_max_name(setting):
    prefix = setting.get("ConstantPrefix")
    if prefix is None or "Max" not in setting:
        return None
    if prefix == "DeviceMemorySize":
        return "kMaxDeviceMemorySize"
    if prefix in ("Bar1Size", "Bar2Size"):
        return "kMaxBarSize"
    if prefix == "GpcCount":
        return "kMaxGpcCount"
    if prefix == "TpcCountPerGpc":
        return "kMaxTpcCountPerGpc"
    if prefix == "SmCountPerTpc":
        return "kMaxSmCountPerTpc"
    return "kMax" + prefix


def emit_header(catalog):
    lines = [
        COPYRIGHT,
        "/**",
        " * @file gam_settings_generated.h",
        " * @brief Generated process-settings catalog for OpenGAM.",
        " */",
        "",
        "#ifndef OPENGAM_UTIL_SETTINGS_GAM_SETTINGS_GENERATED_H",
        "#define OPENGAM_UTIL_SETTINGS_GAM_SETTINGS_GENERATED_H",
        "",
        "#include <cstdint>",
        "#include <limits.h>",
        "",
        "namespace gam",
        "{",
        "namespace util",
        "{",
        "namespace settings",
        "{",
        "",
        "/** Default directory used to discover the settings file when the config-dir environment variable is unset. */",
        f"inline constexpr const char kDefaultConfigDir[] = {cpp_string(catalog['ConfigDir'])};",
        "",
        "/** Configuration file name joined with the config directory when the settings-file environment variable is unset. */",
        f"inline constexpr const char kSettingsFileName[] = {cpp_string(catalog['SettingsFileName'])};",
        "",
        "/** Environment variable that overrides the config directory. */",
        f"inline constexpr const char kEnvConfigDir[] = {cpp_string(catalog['ConfigDirEnv'])};",
        "",
        "/** Environment variable that selects an explicit settings file. */",
        f"inline constexpr const char kEnvSettingsFile[] = {cpp_string(catalog['SettingsFileEnv'])};",
        "",
    ]

    emitted = set()
    for setting in catalog["Settings"]:
        default_name = constant_default_name(setting)
        min_name = constant_min_name(setting)
        max_name = constant_max_name(setting)
        if default_name and default_name not in emitted:
            ctype = "int" if setting["Type"] == "int32" else "std::uint64_t"
            value = str(setting["Default"]) if setting["Type"] == "int32" else cpp_uint64(setting["Default"])
            lines.append(f"/** Catalog default for {setting['Name']}. */")
            lines.append(f"inline constexpr {ctype} {default_name} = {value};")
            lines.append("")
            emitted.add(default_name)
        if min_name and min_name not in emitted:
            ctype = "int" if setting["Type"] == "int32" else "std::uint64_t"
            value = str(setting["Min"]) if setting["Type"] == "int32" else cpp_uint64(setting["Min"])
            lines.append(f"/** Minimum allowed value for {setting['Name']}. */")
            lines.append(f"inline constexpr {ctype} {min_name} = {value};")
            lines.append("")
            emitted.add(min_name)
        if max_name and max_name not in emitted:
            ctype = "int" if setting["Type"] == "int32" else "std::uint64_t"
            value = str(setting["Max"]) if setting["Type"] == "int32" else cpp_uint64(setting["Max"])
            lines.append(f"/** Maximum allowed value for {setting['Name']}. */")
            lines.append(f"inline constexpr {ctype} {max_name} = {value};")
            lines.append("")
            emitted.add(max_name)
        if setting.get("Alignment") and setting["Name"] == "DeviceMemorySize":
            lines.append("/** Required alignment of DeviceMemorySize, in bytes. Matches the 4 KiB page size. */")
            lines.append(f"inline constexpr std::uint64_t kDeviceMemorySizeAlignment = {cpp_uint64(setting['Alignment'])};")
            lines.append("")
        if setting.get("Alignment") and setting["Name"] == "Bar1Size":
            lines.append("/** Required alignment of Bar1Size and Bar2Size, in bytes. Matches the 4 KiB page size. */")
            lines.append(f"inline constexpr std::uint64_t kBarSizeAlignment = {cpp_uint64(setting['Alignment'])};")
            lines.append("")

    lines.extend(
        [
            "/**",
            " * Origin of an effective setting value, from lowest to highest precedence.",
            " */",
            "enum class Source",
            "{",
            "    Default,",
            "    File,",
            "    Environment",
            "};",
            "",
            "/**",
            " * Effective process settings and the source of each value.",
            " *",
            " * Path fields are always NUL-terminated. An empty `settingsFile` means no explicit file was selected. An empty",
            " * `logFile` means the default log destination (both stderr and stdout).",
            " */",
            "struct Settings",
            "{",
        ]
    )

    for setting in catalog["Settings"]:
        field = setting["Field"]
        lines.append(f"    // [{setting['Module']}] {setting['Description']}")
        if setting["Type"] in ("path", "string"):
            lines.append(f"    char {field}[PATH_MAX];")
        else:
            lines.append(f"    {field_type(setting)} {field};")
        lines.append("")
        lines.append(f"    // Origin of {field}.")
        lines.append(f"    Source {source_field(setting)};")
        lines.append("")

    lines.extend(
        [
            "};",
            "",
            "// Fill pSettings with catalog defaults.",
            "void initializeDefaults(Settings* pSettings);",
            "",
            "// Apply one catalog key from a configuration file or environment override.",
            "bool applyNamedSetting(Settings*   pSettings,",
            "                       const char* pKey,",
            "                       const char* pValueBegin,",
            "                       const char* pValueEnd,",
            "                       Source      source);",
            "",
            "// Return the module that owns pKey, or nullptr when the key is unknown.",
            "const char* moduleName(const char* pKey);",
            "",
            "// Apply every catalog environment variable that is set.",
            "void applyEnvironment(Settings* pSettings);",
            "",
            "// Return a short name for a settings source.",
            "const char* sourceName(Source source);",
            "",
            "// Write the effective values and their sources to the logger.",
            "void dumpEffective(const Settings& settings);",
            "",
            "} // namespace settings",
            "} // namespace util",
            "} // namespace gam",
            "",
            "#endif /* OPENGAM_UTIL_SETTINGS_GAM_SETTINGS_GENERATED_H */",
            "",
        ]
    )
    return "\n".join(lines)


def emit_default_assign(setting):
    field = setting["Field"]
    source = source_field(setting)
    setting_type = setting["Type"]
    lines = []
    if setting_type in ("path", "string"):
        default = setting.get("Default", "")
        if default:
            lines.append(f"    copyCString(pSettings->{field}, sizeof(pSettings->{field}), {cpp_string(default)});")
        else:
            lines.append(f"    pSettings->{field}[0] = '\\0';")
    elif setting_type == "bool":
        lines.append(f"    pSettings->{field} = {cpp_bool(setting['Default'])};")
    elif setting_type == "int32":
        default_name = constant_default_name(setting)
        lines.append(f"    pSettings->{field} = {default_name if default_name else setting['Default']};")
    else:
        default_name = constant_default_name(setting)
        lines.append(f"    pSettings->{field} = {default_name if default_name else cpp_uint64(setting['Default'])};")
    lines.append(f"    pSettings->{source} = Source::Default;")
    return "\n".join(lines)


def emit_apply_block(setting):
    field = setting["Field"]
    source = source_field(setting)
    name = setting["Name"]
    setting_type = setting["Type"]
    lines = [f'    if (std::strcmp(pKey, "{name}") == 0)', "    {"]

    if setting_type in ("path", "string"):
        allow_empty = setting.get("AllowEmpty", False)
        if allow_empty:
            lines.append("        if (pValueBegin == pValueEnd)")
            lines.append("        {")
            lines.append(f"            pSettings->{field}[0] = '\\0';")
            lines.append(f"            pSettings->{source}  = source;")
            lines.append("            return true;")
            lines.append("        }")
            lines.append("")
        lines.append("        if (!isValidPath(pValueBegin, pValueEnd) ||")
        lines.append(
            f"            !copyRange(pSettings->{field}, sizeof(pSettings->{field}), pValueBegin, pValueEnd))"
        )
        lines.append("        {")
        lines.append(
            f'            log(LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring invalid value for setting \'{name}\'");'
        )
        lines.append("            return true;")
        lines.append("        }")
        lines.append("")
        lines.append(f"        pSettings->{source} = source;")
        lines.append("        return true;")
    elif setting_type == "bool":
        lines.append("        bool value = false;")
        lines.append("        if (!parseBool(pValueBegin, pValueEnd, &value))")
        lines.append("        {")
        lines.append(
            f'            log(LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring invalid value for setting \'{name}\'");'
        )
        lines.append("            return true;")
        lines.append("        }")
        lines.append("")
        lines.append(f"        pSettings->{field}  = value;")
        lines.append(f"        pSettings->{source} = source;")
        lines.append("        return true;")
    elif setting_type == "int32":
        min_name = constant_min_name(setting)
        max_name = constant_max_name(setting)
        lines.append("        int value = 0;")
        lines.append(
            f"        if (!parseInt(pValueBegin, pValueEnd, &value) || (value < {min_name}) || (value > {max_name}))"
        )
        lines.append("        {")
        lines.append(
            f'            log(LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring invalid value for setting \'{name}\'");'
        )
        lines.append("            return true;")
        lines.append("        }")
        lines.append("")
        lines.append(f"        pSettings->{field}  = value;")
        lines.append(f"        pSettings->{source} = source;")
        lines.append("        return true;")
    else:
        validator = "isValidDeviceMemorySize" if name == "DeviceMemorySize" else "isValidBarSize"
        lines.append("        std::uint64_t value = 0;")
        lines.append(f"        if (!parseUint64(pValueBegin, pValueEnd, &value) || (!{validator}(value)))")
        lines.append("        {")
        lines.append(
            f'            log(LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring invalid value for setting \'{name}\'");'
        )
        lines.append("            return true;")
        lines.append("        }")
        lines.append("")
        lines.append(f"        pSettings->{field}  = value;")
        lines.append(f"        pSettings->{source} = source;")
        lines.append("        return true;")

    lines.append("    }")
    lines.append("")
    return "\n".join(lines)


def emit_env_block(setting):
    field = setting["Field"]
    source = source_field(setting)
    env_name = setting["EnvName"]
    name = setting["Name"]
    setting_type = setting["Type"]
    lines = [
        f'    pRaw = std::getenv("{env_name}");',
        "    if (pRaw != nullptr)",
        "    {",
        "        const char* pBegin = skipSpaces(pRaw);",
        "        const char* pEnd   = trimEnd(pBegin, pBegin + std::strlen(pBegin));",
    ]

    if setting_type in ("path", "string"):
        if setting.get("AllowEmpty", False):
            lines.append("        if (pBegin == pEnd)")
            lines.append("        {")
            lines.append(f"            pSettings->{field}[0] = '\\0';")
            lines.append(f"            pSettings->{source}  = Source::Environment;")
            lines.append("        }")
            lines.append("        else if (!isValidPath(pBegin, pEnd) ||")
            lines.append(f"                 !copyRange(pSettings->{field}, sizeof(pSettings->{field}), pBegin, pEnd))")
        else:
            lines.append("        if (!isValidPath(pBegin, pEnd) ||")
            lines.append(f"            !copyRange(pSettings->{field}, sizeof(pSettings->{field}), pBegin, pEnd))")
        lines.append("        {")
        lines.append("            log(LogLevel::Warn,")
        lines.append("                __FILE__,")
        lines.append("                __LINE__,")
        lines.append("                __func__,")
        lines.append('                "ignoring invalid %s value; keeping the previous setting",')
        lines.append(f'                "{env_name}");')
        lines.append("        }")
        lines.append("        else")
        lines.append("        {")
        lines.append(f"            pSettings->{source} = Source::Environment;")
        lines.append("        }")
    elif setting_type == "bool":
        lines.append("        bool value = false;")
        lines.append("        if (parseBool(pBegin, pEnd, &value))")
        lines.append("        {")
        lines.append(f"            pSettings->{field}  = value;")
        lines.append(f"            pSettings->{source} = Source::Environment;")
        lines.append("        }")
        lines.append("        else")
        lines.append("        {")
        lines.append("            log(LogLevel::Warn,")
        lines.append("                __FILE__,")
        lines.append("                __LINE__,")
        lines.append("                __func__,")
        lines.append('                "ignoring invalid %s value; keeping the previous setting",')
        lines.append(f'                "{env_name}");')
        lines.append("        }")
    elif setting_type == "int32":
        min_name = constant_min_name(setting)
        max_name = constant_max_name(setting)
        lines.append("        int value = 0;")
        lines.append(f"        if (!parseInt(pBegin, pEnd, &value) || (value < {min_name}) || (value > {max_name}))")
        lines.append("        {")
        lines.append("            log(LogLevel::Warn,")
        lines.append("                __FILE__,")
        lines.append("                __LINE__,")
        lines.append("                __func__,")
        lines.append('                "ignoring invalid %s value; keeping the previous setting",')
        lines.append(f'                "{env_name}");')
        lines.append("        }")
        lines.append("        else")
        lines.append("        {")
        lines.append(f"            pSettings->{field}  = value;")
        lines.append(f"            pSettings->{source} = Source::Environment;")
        lines.append("        }")
    else:
        validator = "isValidDeviceMemorySize" if name == "DeviceMemorySize" else "isValidBarSize"
        lines.append("        std::uint64_t value = 0;")
        lines.append(f"        if (!parseUint64(pBegin, pEnd, &value) || (!{validator}(value)))")
        lines.append("        {")
        lines.append("            log(LogLevel::Warn,")
        lines.append("                __FILE__,")
        lines.append("                __LINE__,")
        lines.append("                __func__,")
        lines.append('                "ignoring invalid %s value; keeping the previous setting",')
        lines.append(f'                "{env_name}");')
        lines.append("        }")
        lines.append("        else")
        lines.append("        {")
        lines.append(f"            pSettings->{field}  = value;")
        lines.append(f"            pSettings->{source} = Source::Environment;")
        lines.append("        }")

    lines.append("    }")
    lines.append("")
    return "\n".join(lines)


def emit_dump_block(setting):
    field = setting["Field"]
    source = source_field(setting)
    name = setting["Name"]
    setting_type = setting["Type"]
    if setting_type in ("path", "string"):
        fmt = f"{name}=%s (%s)"
        args = f"settings.{field}, sourceName(settings.{source})"
    elif setting_type == "bool":
        fmt = f"{name}=%s (%s)"
        args = f'settings.{field} ? "true" : "false", sourceName(settings.{source})'
    elif setting_type == "int32":
        fmt = f"{name}=%d (%s)"
        args = f"settings.{field}, sourceName(settings.{source})"
    else:
        fmt = f"{name}=%llu (%s)"
        args = f"static_cast<unsigned long long>(settings.{field}), sourceName(settings.{source})"
    return "\n".join(
        [
            "    log(LogLevel::Info,",
            "        __FILE__,",
            "        __LINE__,",
            "        __func__,",
            f'        "{fmt}",',
            f"        {args});",
        ]
    )


def emit_source(catalog):
    lines = [
        COPYRIGHT,
        '#include "gam_settings_generated.h"',
        "",
        '#include "gam_settings_parse.h"',
        '#include "gam_log.h"',
        "",
        "#include <cstdlib>",
        "#include <cstring>",
        "",
        "namespace gam",
        "{",
        "namespace util",
        "{",
        "namespace settings",
        "{",
        "",
        "// =====================================================================================================================",
        "void initializeDefaults(Settings* pSettings)",
        "{",
    ]
    for setting in catalog["Settings"]:
        lines.append(emit_default_assign(setting))
        lines.append("")
    lines.extend(
        [
            "}",
            "",
            "// =====================================================================================================================",
            "bool applyNamedSetting(Settings*   pSettings,",
            "                       const char* pKey,",
            "                       const char* pValueBegin,",
            "                       const char* pValueEnd,",
            "                       Source      source)",
            "{",
        ]
    )
    for setting in catalog["Settings"]:
        lines.append(emit_apply_block(setting))
    lines.extend(
        [
            "    return false;",
            "}",
            "",
            "// =====================================================================================================================",
            "const char* moduleName(const char* pKey)",
            "{",
            "    if (pKey == nullptr)",
            "    {",
            "        return nullptr;",
            "    }",
            "",
        ]
    )
    for setting in catalog["Settings"]:
        lines.append(f'    if (std::strcmp(pKey, "{setting["Name"]}") == 0)')
        lines.append("    {")
        lines.append(f'        return "{setting["Module"]}";')
        lines.append("    }")
        lines.append("")
    lines.extend(
        [
            "    return nullptr;",
            "}",
            "",
            "// =====================================================================================================================",
            "void applyEnvironment(Settings* pSettings)",
            "{",
            "    const char* pRaw = nullptr;",
            "",
        ]
    )
    for setting in catalog["Settings"]:
        lines.append(emit_env_block(setting))
    lines.extend(
        [
            "}",
            "",
            "// =====================================================================================================================",
            "void dumpEffective(const Settings& settings)",
            "{",
        ]
    )
    for setting in catalog["Settings"]:
        lines.append(emit_dump_block(setting))
    lines.extend(
        [
            "}",
            "",
            "} // namespace settings",
            "} // namespace util",
            "} // namespace gam",
            "",
        ]
    )
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description="Generate OpenGAM settings sources from settings.json.")
    parser.add_argument("-i", "--input", required=True, help="Path to settings.json")
    parser.add_argument("-o", "--outdir", required=True, help="Directory for generated sources")
    args = parser.parse_args()

    with open(args.input, encoding="utf-8") as handle:
        catalog = json.load(handle)

    modules = catalog.get("Modules", [])
    if not modules:
        raise ValueError('settings.json is missing a non-empty "Modules" list')
    module_set = set(modules)
    if len(module_set) != len(modules):
        raise ValueError("settings.json contains duplicate module names")

    for setting in catalog["Settings"]:
        module = setting.get("Module")
        if not module:
            raise ValueError(f'setting {setting["Name"]} is missing "Module"')
        if module not in module_set:
            raise ValueError(f'setting {setting["Name"]} names unknown module "{module}"')

    os.makedirs(args.outdir, exist_ok=True)
    header_path = os.path.join(args.outdir, "gam_settings_generated.h")
    source_path = os.path.join(args.outdir, "gam_settings_generated.cpp")
    with open(header_path, "w", encoding="utf-8") as handle:
        handle.write(emit_header(catalog))
    with open(source_path, "w", encoding="utf-8") as handle:
        handle.write(emit_source(catalog))
    return 0


if __name__ == "__main__":
    sys.exit(main())
