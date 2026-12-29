"""device.json: the writer, the schema check (linux/schema/device.schema.json and its block files in
linux/schema/device.d/, inlined by load_schema), and merge.

The validator implements the draft-07 keywords the schema uses (listed in its description);
a keyword it does not know is an error, so the schema can't silently grow past it.
"""

from __future__ import annotations

import json
import re
from collections import OrderedDict
from pathlib import Path

from .rocknix import ImportError_

SCHEMA_PATH = Path(__file__).resolve().parents[3] / "schema" / "device.schema.json"

_ANNOTATIONS = {"$schema", "$id", "title", "description", "$comment", "default", "examples"}
_KNOWN = _ANNOTATIONS | {"type", "enum", "const", "pattern", "minLength", "minimum", "maximum",
                         "minItems", "maxItems", "uniqueItems", "properties", "required",
                         "additionalProperties", "patternProperties", "propertyNames", "items",
                         "$ref", "anyOf", "definitions"}


def load_schema(path: Path = SCHEMA_PATH) -> dict:
    """device.schema.json with its block files inlined (bundle())."""
    return bundle(json.loads(path.read_text(encoding="utf-8")), path.parent)


def bundle(root: dict, base: Path) -> dict:
    """ROOT with every $ref that names a file (device.d/pad.schema.json, relative to BASE) made
    local: the file's body goes into ROOT's definitions under the file's name without
    ".schema.json" (#/definitions/pad), its own definitions join ROOT's, and the $ref points
    there. A name two files (or a file and ROOT) define differently is an error. A local $ref
    in a block file resolves against the assembled schema (CU-REG-BUILD)."""
    defs = root.setdefault("definitions", OrderedDict())
    loaded: dict = {}

    def add_def(name: str, body, where: str) -> None:
        if name in defs and defs[name] != body:
            raise ImportError_("%s: definition %r is already defined differently" % (where, name))
        defs[name] = body

    def load(rel: str) -> str:
        if rel in loaded:
            return loaded[rel]
        f = base / rel
        if not f.is_file() or ".." in Path(rel).parts:
            raise ImportError_("schema $ref to a missing or outside file: %s" % rel)
        doc = json.loads(f.read_text(encoding="utf-8"), object_pairs_hook=OrderedDict)
        name = f.name[:-len(".schema.json")] if f.name.endswith(".schema.json") else f.stem
        loaded[rel] = name
        for k, v in doc.pop("definitions", OrderedDict()).items():
            add_def(k, v, rel)
        for k in ("$schema", "$id"):
            doc.pop(k, None)
        add_def(name, doc, rel)
        walk(doc)
        for k in list(defs):
            walk(defs[k])
        return name

    def walk(node) -> None:
        if isinstance(node, dict):
            ref = node.get("$ref")
            if isinstance(ref, str) and not ref.startswith("#"):
                rel, _, frag = ref.partition("#")
                name = load(rel)
                node["$ref"] = frag if frag else "#/definitions/%s" % name
            for v in list(node.values()):
                walk(v)
        elif isinstance(node, list):
            for v in node:
                walk(v)

    walk(root)
    return root


def unresolved_refs(schema: dict) -> list:
    """Local $refs of an assembled schema that point nowhere."""
    bad: list = []

    def resolves(ref: str) -> bool:
        node = schema
        for part in ref[2:].split("/"):
            if not isinstance(node, dict) or part not in node:
                return False
            node = node[part]
        return True

    def walk(node, where: str) -> None:
        if isinstance(node, dict):
            ref = node.get("$ref")
            if isinstance(ref, str) and (not ref.startswith("#/") or not resolves(ref)):
                bad.append("%s: %s" % (where or "/", ref))
            for k, v in node.items():
                walk(v, "%s/%s" % (where, k))
        elif isinstance(node, list):
            for i, v in enumerate(node):
                walk(v, "%s/%d" % (where, i))

    walk(schema, "")
    return bad


def _type_ok(v, t: str) -> bool:
    if t == "object":
        return isinstance(v, dict)
    if t == "array":
        return isinstance(v, list)
    if t == "string":
        return isinstance(v, str)
    if t == "integer":
        return isinstance(v, int) and not isinstance(v, bool)
    if t == "number":
        return isinstance(v, (int, float)) and not isinstance(v, bool)
    if t == "boolean":
        return isinstance(v, bool)
    if t == "null":
        return v is None
    raise ImportError_("schema type %r not supported" % t)


def _eq(a, b) -> bool:
    if isinstance(a, bool) != isinstance(b, bool):
        return False
    return a == b


def _matches(pattern: str, text: str) -> bool:
    """A schema pattern as JSON Schema reads it: a last $ is the end of the text, where Python's
    also takes a line end before it."""
    if pattern.endswith("$") and not pattern.endswith("\\$"):
        pattern = pattern[:-1] + r"\Z"
    return re.search(pattern, text) is not None


def validate(doc, schema: dict, root: dict | None = None, where: str = "") -> list:
    """All errors as 'pointer: message' strings; empty when the document is valid."""
    root = root if root is not None else schema
    errs: list = []
    unknown = set(schema) - _KNOWN
    if unknown:
        raise ImportError_("schema keyword(s) not supported: %s" % ", ".join(sorted(unknown)))
    if "$ref" in schema:
        ref = schema["$ref"]
        if not ref.startswith("#/"):
            raise ImportError_("only local $ref supported: %s" % ref)
        node = root
        for part in ref[2:].split("/"):
            node = node[part]
        errs += validate(doc, node, root, where)
    if "type" in schema:
        ts = schema["type"] if isinstance(schema["type"], list) else [schema["type"]]
        if not any(_type_ok(doc, t) for t in ts):
            return errs + ["%s: expected %s" % (where or "/", "/".join(ts))]
    if "const" in schema and not _eq(doc, schema["const"]):
        errs.append("%s: must be %r" % (where or "/", schema["const"]))
    if "enum" in schema and not any(_eq(doc, e) for e in schema["enum"]):
        errs.append("%s: %r not in %r" % (where or "/", doc, schema["enum"]))
    if "anyOf" in schema:
        if not any(not validate(doc, s, root, where) for s in schema["anyOf"]):
            errs.append("%s: %r matches none of the allowed forms" % (where or "/", doc))
    if isinstance(doc, str):
        if "pattern" in schema and not _matches(schema["pattern"], doc):
            errs.append("%s: %r does not match %s" % (where or "/", doc, schema["pattern"]))
        if "minLength" in schema and len(doc) < schema["minLength"]:
            errs.append("%s: too short" % (where or "/"))
    if isinstance(doc, (int, float)) and not isinstance(doc, bool):
        if "minimum" in schema and doc < schema["minimum"]:
            errs.append("%s: below %s" % (where or "/", schema["minimum"]))
        if "maximum" in schema and doc > schema["maximum"]:
            errs.append("%s: above %s" % (where or "/", schema["maximum"]))
    if isinstance(doc, list):
        if "minItems" in schema and len(doc) < schema["minItems"]:
            errs.append("%s: fewer than %d items" % (where or "/", schema["minItems"]))
        if "maxItems" in schema and len(doc) > schema["maxItems"]:
            errs.append("%s: more than %d items" % (where or "/", schema["maxItems"]))
        if schema.get("uniqueItems"):
            seen = [json.dumps(x, sort_keys=True) for x in doc]
            if len(seen) != len(set(seen)):
                errs.append("%s: items not unique" % (where or "/"))
        if "items" in schema:
            for i, item in enumerate(doc):
                errs += validate(item, schema["items"], root, "%s/%d" % (where, i))
    if isinstance(doc, dict):
        for k in schema.get("required", []):
            if k not in doc:
                errs.append("%s: missing %r" % (where or "/", k))
        props = schema.get("properties", {})
        pats = schema.get("patternProperties", {})
        for k, v in doc.items():
            p = "%s/%s" % (where, k)
            if "propertyNames" in schema:
                errs += validate(k, schema["propertyNames"], root, p + " (name)")
            matched = False
            if k in props:
                matched = True
                errs += validate(v, props[k], root, p)
            for pat, sub in pats.items():
                if re.search(pat, k):
                    matched = True
                    errs += validate(v, sub, root, p)
            if not matched:
                ap = schema.get("additionalProperties", True)
                if ap is False:
                    errs.append("%s: property not allowed" % p)
                elif isinstance(ap, dict):
                    errs += validate(v, ap, root, p)
    return errs


def check_refs(doc: dict) -> list:
    """Cross-field rules the schema can't say: pad sources referenced by id must exist."""
    errs = []
    pad = doc.get("pad")
    if not isinstance(pad, dict):
        return errs
    ids = [s.get("id") for s in pad.get("sources", [])]
    if len(ids) != len(set(ids)):
        errs.append("/pad/sources: duplicate id")
    refs = [("/pad/buttons/%d" % i, b.get("source")) for i, b in enumerate(pad.get("buttons", []))]
    refs += [("/pad/sticks/%d" % i, s.get("source")) for i, s in enumerate(pad.get("sticks", []))]
    refs += [("/pad/triggers/%d" % i, s.get("source")) for i, s in enumerate(pad.get("triggers", []))]
    if "rumble" in pad:
        refs.append(("/pad/rumble", pad["rumble"].get("source")))
    for where, sid in refs:
        if sid not in ids:
            errs.append("%s: unknown source %r" % (where, sid))
    seen = set()
    for i, b in enumerate(pad.get("buttons", [])):
        k = (b.get("source"), b.get("code"))
        if k in seen:
            errs.append("/pad/buttons/%d: %s %s mapped twice" % (i, k[0], k[1]))
        seen.add(k)
    return errs


def check(doc: dict, schema: dict | None = None) -> list:
    """The schema's errors; the cross-field rules only for a document of the right shape."""
    return validate(doc, schema or load_schema()) or check_refs(doc)


def merge(base, override):
    """Deep merge: objects merge key by key, anything else is replaced by the override."""
    if isinstance(base, dict) and isinstance(override, dict):
        out = OrderedDict(base)
        for k, v in override.items():
            out[k] = merge(base[k], v) if k in base else v
        return out
    return override


def dumps(doc) -> str:
    return json.dumps(doc, indent=2, ensure_ascii=False) + "\n"
