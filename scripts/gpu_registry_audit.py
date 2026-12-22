#!/usr/bin/env python3
"""Offline Khronos command/signature metadata comparison (not conformance)."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET


def only_api(element, api):
    return not element.get("api") or api in element.get("api").split(",")


def type_categories(root):
    out = {}
    aliases = {}
    for typ in root.findall("./types/type"):
        name = typ.get("name") or typ.findtext("name")
        if not name:
            continue
        category = typ.get("category", "")
        if typ.get("alias"):
            aliases[name] = typ.get("alias")
        if category:
            out[name] = category
        if name.startswith(("PFN_", "GLDEBUGPROC")):
            out[name] = "funcpointer"
        if name == "GLsync":
            out[name] = "handle"
    for _ in range(len(aliases) + 1):
        progress = False
        for n, a in aliases.items():
            if a in out and n not in out:
                out[n] = out[a]
                progress = True
        if not progress:
            break
    return out


def describe(element, categories):
    typ = element.findtext("ptype") or element.findtext("type") or "void"
    name = element.findtext("name") or ""
    declaration = "".join(element.itertext()).strip()
    pointer = "*" in declaration or "[" in declaration
    category = categories.get(typ, "")
    # For void* and untyped proto elements, look at complete declaration.
    prefix = declaration.rsplit(name, 1)[0].strip() if name else declaration
    tags = []
    if pointer:
        tags.append("pointer")
        if re.search(r"\bconst\b", prefix.split("*")[0]):
            tags.append("const-pointee")
        else:
            tags.append("mutable-pointer-review-OUT-INOUT")
    if prefix.count("*") > 1:
        tags.append("nested-pointer")
    if category == "handle":
        tags.append("handle")
    if category == "struct":
        tags.append("struct-review-fields")
    if category == "funcpointer" or typ.startswith(("PFN_", "GLDEBUGPROC")):
        tags.append("callback-or-function-pointer")
    if element.get("len"):
        tags.append("length-coupled")
    return {"name": name, "type": typ, "declaration": declaration,
            "tags": tags, "length": element.get("len"),
            "pointer": pointer, "category": category}


def registry(path, api):
    root = ET.parse(path).getroot()
    categories = type_categories(root)
    definitions, aliases = {}, {}
    for node in root.findall("./commands/command"):
        if not only_api(node, api):
            continue
        proto = node.find("proto")
        alias = node.get("alias")
        if alias and node.get("name"):
            aliases[node.get("name")] = alias
            continue
        if proto is None:
            continue
        name = proto.findtext("name")
        if not name or not only_api(proto, api):
            continue
        ret = describe(proto, categories)
        params = [describe(p, categories) for p in node.findall("param") if only_api(p, api)]
        # OpenGL XML sometimes expresses plain return types without ptype.
        ret["nonvoid"] = ret["declaration"].rsplit(name, 1)[0].strip() != "void"
        definitions[name] = {"return": ret, "params": params}
        alias_node = node.find("alias")
        if alias_node is not None and alias_node.get("name"):
            aliases[name] = alias_node.get("name")
    # Keep exact-name prototypes authoritative, including GL's separate
    # extension declarations. Resolve alias-only commands transitively.
    def resolve(name, visited):
        if name in definitions:
            return definitions[name]
        if name in visited or name not in aliases:
            return None
        return resolve(aliases[name], visited | {name})
    return {n: dict(resolve(n, set()) or {}, alias=aliases.get(n))
            for n in sorted(set(definitions) | set(aliases))}


def clean_c(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def macro_commands(text, api):
    # The command list is an ordered X macro with a backslash per continuation.
    pattern = r"^#define\s+GPU_" + api.upper() + r"_CMD_LIST\(X\)\s*([^\n]*\n(?:[^\n]*\\[ \t]*\n)*[^\n]*)"
    m = re.search(pattern, text, re.M)
    if not m:
        raise ValueError(f"{api} command X macro not found")
    rows = re.findall(r"\bX\(\s*(\w+)\s*,\s*(\w+)\s*\)", m.group(1))
    if not rows:
        raise ValueError(f"{api} command X macro empty")
    return rows


def brace_entries(text):
    """Extract { ... } initializers with balanced braces and string literals."""
    start = None
    depth = 0
    quote = escape = False
    for i, c in enumerate(text):
        if quote:
            if escape:
                escape = False
            elif c == "\\":
                escape = True
            elif c == '"':
                quote = False
            continue
        if c == '"':
            quote = True
        elif c == '{':
            if depth == 0:
                start = i
            depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0 and start is not None:
                yield start, text[start:i+1]
                start = None


def local_sigs(source, api):
    m = re.search(r"\bmesa_" + api + r"_sigs\s*\[[^]]+\]\s*=\s*\{(.*?)\n\s*\};",
                  source, re.S)
    if not m:
        raise ValueError(f"mesa_{api}_sigs table missing")
    table = m.group(1)
    records = {}
    for start, row in brace_entries(table):
        prefix = table[:start]
        index = re.search(r"\[([^]]+)\]\s*=\s*$", prefix)
        if not index:
            raise ValueError(f"unsupported initializer near {row[:80]}")
        idx = index.group(1).strip()
        n = re.search(r'\.name\s*=\s*"([^"]+)"', row)
        argc = re.search(r"\.argc\s*=\s*(\d+)", row)
        ret = re.search(r"\.has_ret\s*=\s*(\d+)", row)
        if idx in records:
            raise ValueError(f"duplicate initializer for {api} index {idx}")
        if re.search(r"\.name\s*=\s*NULL", row):
            # A deliberately empty designated slot is not a callable signature.
            continue
        if row.strip() in ("{0}", "{ 0 }", "{}"):
            continue
        if api == "vk" and argc and int(argc.group(1)) == 0 and not ret:
            continue
        if not argc or not ret:
            raise ValueError(f"unsupported initializer at {api} index {idx}")
        gltypes = re.search(r"\.types\s*=\s*\{([^}]*)\}", row)
        vkargs = re.search(r"\.a\s*=\s*\{((?:\s*\{[^}]*\}\s*,?)*)\}", row)
        types = ([v.strip() for v in gltypes.group(1).split(",") if v.strip()] if gltypes
                 else [v.split(",")[0].strip() for v in re.findall(r"\{([^}]*)\}", vkargs.group(1))]
                 if vkargs else [])
        records[idx] = {"name": n.group(1) if n else None, "argc": int(argc.group(1)),
                        "has_ret": bool(int(ret.group(1))), "types": types,
                        "initializer": re.sub(r"\s+", "", row)}
    return records


VK_KINDS = {n: i for i, n in enumerate(("M_VA_SCALAR", "M_VA_HANDLE", "M_VA_PSTRUCT",
    "M_VA_PSTRUCT_ARR", "M_VA_POUT_STRUCT", "M_VA_POUT_HANDLE", "M_VA_PSCALAR_IN",
    "M_VA_PSCALAR_OUT", "M_VA_POPEN", "M_VA_PSTR"))}


def kind_number(value):
    if value in VK_KINDS:
        return VK_KINDS[value]
    try:
        # Arg kind uses low nibble; upper bits describe flags.
        return int(value, 0) & 15
    except ValueError:
        return None


def review_types(api, params, kinds):
    warnings = []
    for i, param in enumerate(params):
        if i >= len(kinds):
            warnings.append(f"parameter {i} {param['name']}: no explicit transport kind (C default may apply)")
            continue
        value = kinds[i]
        if api == "gl":
            if param["pointer"] and value != "M_T_P":
                warnings.append(f"parameter {i} {param['name']}: declared pointer encoded as {value}; verify offset/pointer semantics")
            elif not param["pointer"] and not any(tag in param["tags"] for tag in ("handle", "callback-or-function-pointer")):
                expected = "M_T_F" if param["type"] in ("GLfloat", "GLclampf") else "M_T_D" if param["type"] in ("GLdouble", "GLclampd") else "M_T_I"
                if expected != value:
                    warnings.append(f"parameter {i} {param['name']}: expected {expected}, table has {value}")
        else:
            kind = kind_number(value)
            if kind is None:
                warnings.append(f"parameter {i} {param['name']}: unrecognized kind {value}")
            elif param["pointer"] and kind in (0, 1):
                warnings.append(f"parameter {i} {param['name']}: declared pointer encoded as {value}")
            elif not param["pointer"] and param["category"] == "handle" and kind != 1:
                warnings.append(f"parameter {i} {param['name']}: handle encoded as {value}")
            elif not param["pointer"] and param["category"] not in ("handle", "funcpointer") and kind >= 2:
                warnings.append(f"parameter {i} {param['name']}: scalar encoded with pointer kind {value}")
    return warnings


def audit(api, commands, sigs, official):
    def retired(name):
        return name.startswith("GPU_RETIRED_")

    def get_sig(i, enum):
        keys = (str(i), f"GPU_CMD_{enum} - GPU_CMD_{api.upper()}_FIRST", f"GPU_CMD_{enum}-GPU_CMD_{api.upper()}_FIRST")
        key = next((k for k in keys if k in sigs), None)
        return key, sigs.get(key)

    local_names = {name for _, name in commands if not retired(name)}
    count = Counter(name for _, name in commands)
    groups = {}
    for i, (enum, name) in enumerate(commands):
        groups.setdefault(name, []).append(get_sig(i, enum)[1])
    rows = []
    unused = set(sigs)
    for i, (enum, name) in enumerate(commands):
        key, sig = get_sig(i, enum)
        if key:
            unused.discard(key)
        ref = official.get(name)
        errors, warnings = [], []
        status = "metadata"
        if retired(name):
            status = "retired"
            if sig is not None:
                errors.append("retired slot must not have a callable signature")
            rows.append({"index": i, "enum": enum, "name": name, "status": status, "native_alias": None,
                         "signature": sig, "registry_prototype": None, "errors": errors, "warnings": warnings})
            continue
        if count[name] != 1:
            # Distinct fixed numeric slots are intentional compatibility aliases
            # only if they have exactly the same nonempty C initializer.
            if sig is not None and all(other == sig for other in groups[name]):
                status = "compatible-duplicate"
            else:
                errors.append("duplicate opcode name")
        if not ref:
            errors.append("name absent from registry")
        elif "params" not in ref:
            errors.append("alias target missing or cyclic")
        if sig is None:
            status = "unimplemented"
            errors.append("signature missing")
        elif ref and "params" in ref:
            if sig["name"] and sig["name"] != name:
                errors.append(f"signature name {sig['name']} != opcode name")
            if sig["argc"] != len(ref["params"]):
                errors.append(f"argc {sig['argc']} != {len(ref['params'])}")
            if sig["has_ret"] != ref["return"]["nonvoid"]:
                errors.append("non-void return presence mismatch")
            warnings.extend(review_types(api, ref["params"], sig["types"]))
        if ref and ref.get("return"):
            if any(t in ref["return"]["tags"] for t in ("pointer", "callback-or-function-pointer", "handle")):
                warnings.append("returned pointer/function/handle requires explicit local representation and lifetime")
        rows.append({"index": i, "enum": enum, "name": name, "status": status, "native_alias": ref.get("alias") if ref else None,
                     "signature": sig, "registry_prototype": ref, "errors": errors, "warnings": warnings})
    absent = sorted(set(official) - local_names)
    alias_candidates = [n for n in absent if official[n].get("alias") in local_names]
    return {"registry_commands": len(official), "local_opcodes": len(commands),
            "local_unique_names": len(local_names),
            "retired_slots": sum(r["status"] == "retired" for r in rows),
            "compatible_duplicate_slots": sum(r["status"] == "compatible-duplicate" for r in rows),
            "opcodes_with_metadata_errors": sum(bool(r["errors"]) for r in rows),
            "opcodes_with_kind_review": sum(bool(r["warnings"]) for r in rows),
            "unmapped_signature_indices": sorted(unused), "registry_names_without_opcode": absent,
            "absent_alias_target_has_opcode": alias_candidates, "opcodes": rows}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1], help="LuOS checkout")
    ap.add_argument("--gl", type=Path, required=True, help="local Khronos gl.xml")
    ap.add_argument("--vk", type=Path, required=True, help="local Khronos vk.xml")
    ap.add_argument("--format", choices=("text", "json"), default="text")
    ap.add_argument("--strict", action="store_true", help="exit 1 for structural metadata errors (not mere warnings or registry commands absent in LuOS)")
    args = ap.parse_args(argv)
    try:
        d = args.root / "src/drivers/GPU"
        header = clean_c((d / "gpu_core.h").read_text())
        source = clean_c((d / "mesa_sigs.c").read_text())
        report = {"scope": "Opcode/registry ABI metadata only. Matching does not validate marshaling, pointer direction, nested layouts, dispatch, device support, or Khronos conformance."}
        for api, path in (("gl", args.gl), ("vk", args.vk)):
            result = audit(api, macro_commands(header, api), local_sigs(source, api),
                           registry(path, "gl" if api == "gl" else "vulkan"))
            result["registry_sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
            report[api] = result
        if args.format == "json":
            print(json.dumps(report, indent=2))
        else:
            print(report["scope"])
            for api in ("gl", "vk"):
                result = report[api]
                print(f"{api.upper()}: {result['local_opcodes']} opcodes, {result['local_unique_names']} distinct names, "
                      f"{result['opcodes_with_metadata_errors']} metadata errors, {result['opcodes_with_kind_review']} kind-review rows; "
                      f"{result['retired_slots']} retired slots, {result['compatible_duplicate_slots']} compatible duplicate slots; "
                      f"{len(result['registry_names_without_opcode'])} registry names absent.")
                print(f"Registry SHA256 {result['registry_sha256']}")
                for r in result["opcodes"]:
                    if r["errors"]:
                        print(f"  [{r['index']}] {r['name']}: " + "; ".join(r["errors"]))
                if result["unmapped_signature_indices"]:
                    print("  unmapped signatures: " + ", ".join(result["unmapped_signature_indices"]))
            print("Use --format json for all prototypes, aliases, parameter risk tags and kind warnings.")
        if args.strict and any(report[a]["opcodes_with_metadata_errors"] or report[a]["unmapped_signature_indices"] for a in ("gl", "vk")):
            return 1
    except (OSError, ValueError, ET.ParseError) as e:
        print(f"audit failed: {e}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
