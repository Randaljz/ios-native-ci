#!/usr/bin/env python3
"""Generate src/swiftui_common.c: common SwiftUI/AppIntents surface.

Clean-room: input is only mangled symbol names that official,
unencrypted guest apps import (catalog report.json missing lists).
No Apple code, headers, or binaries; every implementation is ours.

Selection (the whole point of this lane):
  - symbol mentions SwiftUI (7SwiftUI) or AppIntents (10AppIntents)
  - missing in >= 2 distinct bundle ids across the catalogs
    (Delta counted once even though two Delta builds were catalogued)
  - not already bound by another src/*.c symbol table
  - length < 255: catalogues predating the loader 512-char trace fix
    truncated longer names at 255, so those entries cannot bind the
    real import and are reported, not emitted.

Buckets, same honest semantics as scripts/gen-swift-swiftui.py:
  data  descriptor/metadata/witness/associated-type symbols: distinct
        zeroed static storage (identity only, contents zero).
  Ma    metadata accessor: ina_fake_metadata(name).
  real  small values in our own encoding: enum-case/static tags,
        Color/Font/UnitPoint payloads, EnvironmentValues slots with
        documented defaults, identity view modifiers (modifier
        dropped, view preserved), struct constructors (zeroed sret
        + tag + first args), rawValue identity, enum equality.
  stub  every other function: trace (INA_SWIFTUI_TRACE=1) + return
        0/NULL. Builds no view, opens no URL, runs no closure.

Usage:
    scripts/gen-swiftui-common.py [--catalog GLOB ...] [--output PATH]
Default catalogs: /tmp/catalog-{local,util,emu,media}/*/report.json
"""
import argparse
import collections
import glob
import json
import pathlib
import re
import sys

# (category, kind, suffix test) -- order matters: QOMQ/vpMV/Tq before
# the function suffixes they can end with, FWC before F, vgZ before vg.
RULES = [
    ("opaque type descriptor (QOMQ)", "data", lambda s: s.endswith("QOMQ")),
    ("property descriptor (vpMV)", "data", lambda s: s.endswith("vpMV")),
    ("nominal type descriptor (Mn)", "data", lambda s: s.endswith("Mn")),
    ("protocol descriptor (Mp)", "data", lambda s: s.endswith("Mp")),
    ("protocol conformance descriptor (Mc)", "data",
     lambda s: s.endswith("Mc")),
    ("protocol witness table (WP)", "data", lambda s: s.endswith("WP")),
    ("method descriptor (Tq)", "data", lambda s: s.endswith("Tq")),
    ("associated conformance descriptor (Tn)", "data",
     lambda s: s.endswith("Tn")),
    ("base conformance descriptor (Tb)", "data",
     lambda s: s.endswith("Tb")),
    ("associated type descriptor (PTl)", "data",
     lambda s: s.endswith("PTl")),
    ("async function pointer (Tu)", "data", lambda s: s.endswith("Tu")),
    ("type metadata (VN)", "data", lambda s: s.endswith("VN")),
    ("nested type descriptor (ON)", "data", lambda s: s.endswith("ON")),
    ("metadata accessor (Ma)", "func", lambda s: s.endswith("Ma")),
    ("enum case constructor (FWC)", "func", lambda s: s.endswith("FWC")),
    ("resilient dispatch thunk (Tj)", "func", lambda s: s.endswith("Tj")),
    ("mutable addressor (vM)", "func", lambda s: s.endswith("vM")),
    ("subscript materialize/set/get (uiM/uis/uig)", "func",
     lambda s: s.endswith(("uiM", "uis", "uig"))),
    ("initializer (fC/fc)", "func",
     lambda s: s.endswith("fC") or s.endswith("fc")),
    ("getter (vg/vgZ/ig)", "func",
     lambda s: s.endswith(("vgZ", "vg", "ig"))),
    ("setter (vs)", "func", lambda s: s.endswith("vs")),
    ("other function/method (F/FZ)", "func",
     lambda s: s.endswith("F") or s.endswith("FZ")),
]

MODULE_RE = re.compile(r"^_\$s(\d+)")


def classify(sym):
    for category, kind, test in RULES:
        if test(sym):
            return category, kind
    raise ValueError(f"unclassified symbol (no suffix rule matched): {sym}")


def module_of(sym):
    if "10AppIntents" in sym:
        return "AppIntents"
    if "7SwiftUI" in sym:
        return "SwiftUI"
    raise ValueError(f"not SwiftUI/AppIntents: {sym}")


def tag_of(sym):
    """Stable distinct small tag per symbol (FNV-1a, low 31 bits)."""
    h = 2166136261
    for b in sym.encode():
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return (h & 0x7FFFFFFF) | 1


# ---------------------------------------------------------------------------
# REAL implementations, our own value encoding (see generated header).
# Kinds: tag, color, font, font_custom, font_system3, weight, unitpoint,
# anim_duration, rawvalue, eq, bool_true, env_get, env_set, env_get_d,
# env_set_d, identity, ctor_zero.  Only symbols in the selection emit.
# ---------------------------------------------------------------------------
_S = "_$s7SwiftUI"
_A = "_$s10AppIntents"
REAL = {
    # Color / Font / UnitPoint payloads (public default values)
    f"{_S}5ColorV5brownACvgZ": ("color", (0.635, 0.518, 0.369, 1.0)),
    f"{_S}4FontV7calloutACvgZ": ("font", (16.0, 0, 0, 0)),
    f"{_S}4FontV6WeightV5heavyAEvgZ": ("weight", (0.56,)),
    f"{_S}4FontV6custom_4sizeACSS_12CoreGraphics7CGFloatVtFZ":
        ("font_custom", ()),
    f"{_S}4FontV6system_6design6weightA2C9TextStyleO_AC6DesignOSgAC6WeightVSgtFZ":
        ("font_system3", ()),
    f"{_S}9UnitPointV11topTrailingACvgZ": ("unitpoint", (1.0, 0.0)),
    f"{_S}9UnitPointV7leadingACvgZ": ("unitpoint", (0.0, 0.5)),
    f"{_S}9UnitPointV8trailingACvgZ": ("unitpoint", (1.0, 0.5)),
    f"{_S}9AnimationV7easeOut8durationACSd_tFZ": ("anim_duration", ()),
    f"{_S}4EdgeO8rawValueACSgs4Int8V_tcfC": ("rawvalue", ()),
    f"{_S}14ReservedRegionV12QueryOptionsV8rawValueAESi_tcfC":
        ("rawvalue", ()),
    # Enum equality on our tag encoding
    f"{_S}10ScenePhaseO2eeoiySbAC_ACtFZ": ("eq", ()),
    f"{_S}15LayoutDirectionO2eeoiySbAC_ACtFZ": ("eq", ()),
    # PreferenceKey documented defaults
    f"{_S}13PreferenceKeyPAAE17_isReadableByHostSbvgZ": ("bool_true", ()),
    f"{_S}13PreferenceKeyPAAE22_includesRemovedValuesSbvgZ": ("zero", ()),
    # Static getters whose honest value is empty/nil, not a tag
    f"{_A}24PersistentlyIdentifiablePAAE20persistentIdentifierSSvgZ":
        ("zero", ()),
    f"{_A}0A4EnumPAAE28defaultResolverSpecificationQrvgZ": ("zero", ()),
    f"{_A}0A6EntityPAAE28defaultResolverSpecificationAA05EmptyeF0VyxGvgZ":
        ("zero", ()),
    f"{_S}12FileDocumentPAAE20writableContentTypesSay22UniformTypeIdentifiers6UTTypeVGvgZ":
        ("zero", ()),
    f"{_S}6LayoutPAAE16layoutPropertiesAA0cE0VvgZ": ("zero", ()),
    "_$s7Combine16ObservableObjectP7SwiftUIE16environmentStores"
    "15WritableKeyPathCyAD17EnvironmentValuesVxSgGvgZ": ("zero", ()),
}

# EnvironmentValues slots: one global environment (single scene, as in
# swift_swiftui.c). Default is a word; ("tag", symbol) means the tag of
# that enum-case symbol so equality with the case holds in our encoding.
ENV = {
    "scenePhase": ("word", ("tag", f"{_S}10ScenePhaseO6activeyA2CmFWC")),
    "accentColor": ("word", 0),          # Optional<Color> nil
    "tint": ("word", 0),                 # Optional<AnyShapeStyle> nil
    "textCase": ("word", 0),             # Optional<Text.Case> nil
    "textContentType": ("word", 0),      # Optional<String> nil
    "verticalSizeClass": ("word", 0),    # Optional nil
    "dynamicTypeSize": ("word",
                        ("tag", f"{_S}15DynamicTypeSizeO5largeyA2CmFWC")),
    "layoutDirection": ("word",
                        ("tag", f"{_S}15LayoutDirectionO11leftToRightyA2CmFWC")),
    "allowsTightening": ("word", 1),
    "accessibilityReduceMotion": ("word", 0),
    "_buttonBorderShape": ("word",
                           ("tag", f"{_S}17ButtonBorderShapeV9automaticACvgZ")),
    "openURL": ("word", 0),              # OpenURLAction, no handler
    "displayScale": ("double", 3.0),     # matches uikit.c scale = 3
}
ENV_RE = re.compile(
    r"^_\$s7SwiftUI17EnvironmentValuesV(\d+)(\w+?)(?:AA|12CoreGraphics|SS|Sb)")

# Identity modifiers: modifier dropped, self (x20) preserved. View/Scene/
# Transition extension methods returning an opaque Qr, plus named
# value-transform methods on Text/Image/Glass/Animation/Gesture and
# ModifiedContent accessibility transforms.
IDENTITY_SUBSTR = [
    "15ModifiedContentVA2A31AccessibilityAttachmentModifierVRs_rlE",
    "4TextV10monospaced", "4TextV13strikethrough",
    "4TextV15monospacedDigit", "5ImageV13interpolation",
    "5ImageV13renderingMode", "5ImageV19symbolRenderingMode",
    "5GlassV11interactive", "9AnimationV11repeatCount",
    "7GesturePAAE7onEnded", "7GesturePAASQ5ValueRpzrlE9onChanged",
]
# Class constructors return an object pointer in x0; a tag there would
# be a wild pointer, so these stay zero stubs (nil), never ctor_zero.
CLASS_CTOR_SUBSTR = ["15IntentParameterC", "19UIHostingControllerC",
                     "14EntityPropertyC"]


def real_of(sym):
    if sym in REAL:
        return REAL[sym]
    m = ENV_RE.match(sym)
    if m and m.group(2) in ENV and sym.endswith(("vg", "vs")):
        kind, _default = ENV[m.group(2)]
        if sym.endswith("vg"):
            return ("env_get_d" if kind == "double" else "env_get",
                    (m.group(2),))
        return ("env_set_d" if kind == "double" else "env_set",
                (m.group(2),))
    if sym.endswith("FWC"):
        return ("tag", ())
    if sym.endswith("vgZ"):
        # Static enum/struct values: distinct identity tag. Bool/String/
        # Array/Dictionary/opaque statics are in REAL as zero above;
        # anything else ending Sb/SS/Say/SD/Qr stays a zero stub.
        if re.search(r"(Sb|SS|Say|SD|Qr)vgZ$", sym):
            return ("zero", ())
        return ("tag", ())
    if sym.endswith(("fC", "fc")):
        if any(p in sym for p in CLASS_CTOR_SUBSTR):
            return None
        return ("ctor_zero", ())
    if sym.endswith("F") and ("Qr" in sym or "15ModifiedContentV" in sym) \
            and ("4ViewPAAE" in sym or "5ScenePAAE" in sym
                 or "10TransitionPAAE" in sym):
        return ("identity", ())
    if any(p in sym for p in IDENTITY_SUBSTR) and sym.endswith("F"):
        return ("identity", ())
    return None


C_HELPERS = r'''
/* ---- real small-value implementations (our own encoding) ----
   Swift arm64: indirect result in x8, self/context in x20. Values
   are written as up to 4 words into the sret buffer (when present
   and 8-aligned) and mirrored in x0/x1. This encoding is ours, not
   Apple's struct layout: it preserves identity/distinctness and
   the documented payload (RGBA, font size, unit point, env slot),
   nothing more. Stubs never touch x8: for Void/register returns it
   is not a result pointer. */
#include <string.h>
struct InaSuicPair { long x0; long x1; };
static void ina_suic_put(void *sret, long w0, long w1, long w2, long w3) {
    long *p = (long *)sret;
    if (!p || ((unsigned long)p & 7UL)) return;
    p[0] = w0; p[1] = w1; p[2] = w2; p[3] = w3;
}
static long ina_suic_dbits(double d) { long v; memcpy(&v, &d, 8); return v; }
/* EnvironmentValues slots: one global environment (see header). */
static long ina_suic_env[16];
static double ina_suic_env_d[16];
static int ina_suic_env_set_[16];
#if defined(__aarch64__)
#define INA_SUIC_CAPTURE \
    void *ina_sret; void *ina_self; \
    __asm__ volatile("mov %0, x8" : "=r"(ina_sret)); \
    __asm__ volatile("mov %0, x20" : "=r"(ina_self))
#else
/* Host (x86_64) build is link/unit-check only: no sret/self regs. */
#define INA_SUIC_CAPTURE void *ina_sret = NULL; void *ina_self = NULL
#endif
'''


def env_default(name):
    kind, default = ENV[name]
    if isinstance(default, tuple):
        return tag_of(default[1])
    return default


def real_body(sym, kind, params, idx, env_slots):
    tag = tag_of(sym)
    name = f"ina_suic_real_{idx}"
    sig = (f"static struct InaSuicPair {name}(long a0, long a1, long a2, "
           f"long a3, double d0, double d1, double d2)")
    lines = [sig + " {"]
    lines.append("    INA_SUIC_CAPTURE; (void)ina_sret; (void)ina_self; "
                 "(void)a2; (void)a3; (void)d2;")
    if kind == "color":
        r, g, b, a = params
        lines.append(f"    ina_suic_put(ina_sret, ina_suic_dbits({r}), "
                     f"ina_suic_dbits({g}), ina_suic_dbits({b}), "
                     f"ina_suic_dbits({a})); (void)a0; (void)a1; "
                     f"(void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuicPair){{{tag}L, 0}};")
    elif kind == "font":
        size, weight, design, style = params
        lines.append(f"    ina_suic_put(ina_sret, ina_suic_dbits({size}), "
                     f"{weight}L, {design}L, {style}L); (void)a0; (void)a1; "
                     f"(void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuicPair){{{tag}L, 0}};")
    elif kind == "font_custom":
        lines.append("    ina_suic_put(ina_sret, ina_suic_dbits(d0), a0, "
                     "a1, 0); (void)d1;")
        lines.append(f"    return (struct InaSuicPair){{{tag}L, 0}};")
    elif kind == "font_system3":
        lines.append("    ina_suic_put(ina_sret, 0, a2, a1, a0); "
                     "(void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuicPair){{{tag}L, 0}};")
    elif kind == "weight":
        (v,) = params
        lines.append(f"    ina_suic_put(ina_sret, ina_suic_dbits({v}), "
                     f"{tag}L, 0, 0); (void)a0; (void)a1; (void)d0; "
                     f"(void)d1;")
        lines.append("    return (struct InaSuicPair)"
                     f"{{ina_suic_dbits({v}), {tag}L}};")
    elif kind == "unitpoint":
        x, y = params
        lines.append(f"    ina_suic_put(ina_sret, ina_suic_dbits({x}), "
                     f"ina_suic_dbits({y}), {tag}L, 0); (void)a0; "
                     f"(void)a1; (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuicPair){{{tag}L, 0}};")
    elif kind == "anim_duration":
        lines.append(f"    ina_suic_put(ina_sret, {tag}L, "
                     "ina_suic_dbits(d0), 0, 0); (void)a0; (void)a1; "
                     "(void)d1;")
        lines.append(f"    return (struct InaSuicPair){{{tag}L, 0}};")
    elif kind in ("tag", "ctor_zero"):
        # Payload/args preserved in words 1-2, identity tag in word 0.
        lines.append(f"    ina_suic_put(ina_sret, {tag}L, a0, a1, 0); "
                     "(void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuicPair){{{tag}L, a0}};")
    elif kind == "rawvalue":
        lines.append(f"    ina_suic_put(ina_sret, a0, {tag}L, 0, 0); "
                     "(void)a1; (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuicPair){{a0, {tag}L}};")
    elif kind == "eq":
        lines.append("    (void)d0; (void)d1;")
        lines.append("    return (struct InaSuicPair){a0 == a1, 0};")
    elif kind == "bool_true":
        lines.append("    (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append("    return (struct InaSuicPair){1, 0};")
    elif kind == "zero":
        lines.append("    (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append("    return (struct InaSuicPair){0, 0};")
    elif kind == "env_get":
        slot = env_slots[params[0]]
        lines.append(f"    long v = ina_suic_env_set_[{slot}] ? "
                     f"ina_suic_env[{slot}] : {env_default(params[0])}L;")
        lines.append(f"    ina_suic_put(ina_sret, v, {tag}L, 0, 0); "
                     "(void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuicPair){{v, {tag}L}};")
    elif kind == "env_set":
        slot = env_slots[params[0]]
        lines.append(f"    ina_suic_env[{slot}] = a0; "
                     f"ina_suic_env_d[{slot}] = d0; "
                     f"ina_suic_env_set_[{slot}] = 1; (void)a1; (void)d1;")
        lines.append("    return (struct InaSuicPair){0, 0};")
    elif kind == "env_get_d":
        slot = env_slots[params[0]]
        lines.append(f"    double v = ina_suic_env_set_[{slot}] ? "
                     f"ina_suic_env_d[{slot}] : {ENV[params[0]][1]};")
        lines.append("    ina_suic_put(ina_sret, ina_suic_dbits(v), "
                     "0, 0, 0); (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append("    return (struct InaSuicPair)"
                     "{ina_suic_dbits(v), 0};")
    elif kind == "env_set_d":
        slot = env_slots[params[0]]
        lines.append(f"    ina_suic_env_d[{slot}] = d0; "
                     f"ina_suic_env_set_[{slot}] = 1; (void)a0; "
                     f"(void)a1; (void)d1;")
        lines.append("    return (struct InaSuicPair){0, 0};")
    elif kind == "identity":
        lines.append("    if (ina_sret && ina_self && "
                     "!((unsigned long)ina_sret & 7UL) && "
                     "!((unsigned long)ina_self & 7UL) && "
                     "ina_sret != ina_self) "
                     "memcpy(ina_sret, ina_self, 32);")
        lines.append("    (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append("    return (struct InaSuicPair)"
                     "{(long)ina_self, 0};")
    else:
        raise ValueError(f"unknown real kind {kind}")
    lines.append("}")
    return lines


def main():
    repo = pathlib.Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--catalog", action="append", default=[],
                    help="glob of report.json files (repeatable)")
    ap.add_argument("--output",
                    default=str(repo / "src" / "swiftui_common.c"))
    args = ap.parse_args()
    patterns = args.catalog or [
        f"/tmp/catalog-{d}/*/report.json"
        for d in ("local", "util", "emu", "media")]

    files = sorted({f for p in patterns for f in glob.glob(p)})
    if not files:
        sys.exit(f"error: no catalog reports match {patterns}")
    apps_of = collections.defaultdict(set)
    for path in files:
        report = json.loads(pathlib.Path(path).read_text())
        bundle = report["app"]["bundle_id"]
        for sym in set(report["missing_names"]):
            if "7SwiftUI" in sym or "10AppIntents" in sym:
                apps_of[sym].add(bundle)
    common = sorted(s for s, a in apps_of.items() if len(a) >= 2)
    truncated = [s for s in common if len(s) >= 255]
    common = [s for s in common if len(s) < 255]

    # Exclude symbols another surface already binds (scan symbol-table
    # rows in src/*.c, excluding our own output for idempotence).
    out_path = pathlib.Path(args.output).resolve()
    existing = set()
    for src in sorted((repo / "src").glob("*.c")):
        if src.resolve() == out_path:
            continue
        existing |= set(re.findall(r'\{"(_\$s[^"]+)"',
                                   src.read_text(errors="ignore")))
    symbols = [s for s in common if s not in existing]
    already = len(common) - len(symbols)
    bad = [s for s in symbols if not re.fullmatch(r"[A-Za-z0-9_$]+", s)]
    if bad:
        sys.exit(f"error: symbols outside safe charset: {bad}")

    rows, cat_count, kind_count, mod_count = [], collections.Counter(), \
        collections.Counter(), collections.Counter()
    data_index = fn_index = ma_index = real_index = 0
    real_kinds = collections.Counter()
    env_slots = {}
    for sym in symbols:
        category, kind = classify(sym)
        cat_count[category] += 1
        mod_count[module_of(sym)] += 1
        real = real_of(sym) if kind == "func" else None
        if real and real[0].startswith("env_"):
            env_slots.setdefault(real[1][0], len(env_slots))
        if kind == "data":
            addr = f"(void *)&ina_suic_data[{data_index}]"
            data_index += 1
            kind_count["data"] += 1
        elif sym.endswith("Ma"):
            addr = f"(void *)ina_suic_ma_{ma_index}"
            ma_index += 1
            kind_count["ma"] += 1
        elif real:
            addr = f"(void *)ina_suic_real_{real_index}"
            real_index += 1
            kind_count["real"] += 1
            real_kinds[real[0]] += 1
        else:
            addr = f"(void *)ina_suic_fn_{fn_index}"
            fn_index += 1
            kind_count["stub"] += 1
        rows.append((sym, addr, real))
    if len(env_slots) > 16:
        sys.exit("error: env slots exceed ina_suic_env[16]")

    out = []
    out.append("/* GENERATED by scripts/gen-swiftui-common.py -- do not edit.")
    out.append("   Regenerate: scripts/gen-swiftui-common.py")
    out.append(" *")
    out.append(" * Clean-room common SwiftUI / AppIntents surface: symbols")
    out.append(" * missing in >= 2 distinct official guest apps across")
    out.append(" * the catalog report.json files, minus")
    out.append(" * symbols another surface already binds. No app-specific")
    out.append(" * symbols, no Apple code, headers, or binaries.")
    out.append(" *")
    out.append(f" * Selection: {len(apps_of)} SwiftUI/AppIntents missing names,")
    out.append(f" * {len(common) + len(truncated)} in >= 2 apps, "
               f"{len(truncated)} dropped as")
    out.append(" * 255-char truncated catalogue entries (cannot bind),")
    out.append(f" * {already} already bound elsewhere, {len(symbols)} emitted here.")
    out.append(" *")
    out.append(" * HONEST LIMITS, by design:")
    out.append(" * - Descriptor/metadata/witness symbols: distinct zeroed")
    out.append(" *   static storage (identity only, no flags, fields,")
    out.append(" *   requirements, or witness entries).")
    out.append(" * - Metadata accessors (Ma): ina_fake_metadata() -- our")
    out.append(" *   fake metadata/VWT, not Apple's layout.")
    out.append(" * - Real small values (enum/static tags, Color/Font/")
    out.append(" *   UnitPoint payloads, EnvironmentValues slots, identity")
    out.append(" *   modifiers, struct constructors): our own encoding in")
    out.append(" *   <= 4 sret words + x0/x1. EnvironmentValues is ONE")
    out.append(" *   global slot per key, not per-instance; identity")
    out.append(" *   modifiers drop the modifier and preserve the view;")
    out.append(" *   constructors zero 32 sret bytes + tag and keep a0/a1")
    out.append(" *   only. None of this renders anything.")
    out.append(" * - Every other function: trace stub (INA_SWIFTUI_TRACE=1)")
    out.append(" *   returning 0/NULL; it builds no view, opens no URL,")
    out.append(" *   and runs no closure (e.g. withAnimation body).")
    out.append(" *")
    out.append(f" * Symbols: {len(symbols)} total ({kind_count['data']} data, "
               f"{kind_count['ma']} metadata accessors, "
               f"{kind_count['real']} real, {kind_count['stub']} stubs).")
    out.append(" * By module: " + ", ".join(
        f"{m} {mod_count[m]}" for m in sorted(mod_count)) + ".")
    out.append(" * Real by kind: " + ", ".join(
        f"{k} {real_kinds[k]}" for k in sorted(real_kinds)) + ".")
    out.append(" * By category:")
    for category, _kind, _test in RULES:
        if cat_count[category]:
            out.append(f" *   {cat_count[category]:4d}  {category}")
    out.append(" */")
    out.append("#include <stddef.h>")
    out.append('#include "ina_internal.h"')
    out.append("")
    out.append("struct InaSym { const char *name; void *addr; };")
    out.append("")
    out.append("/* Trace stubs (INA_SWIFTUI_TRACE=1): log name, return 0. */")
    out.append("#include <stdio.h>")
    out.append("#include <stdlib.h>")
    out.append("static void ina_suic_trace(const char *name) {")
    out.append("    static int enabled = -1;")
    out.append("    static int count = 0;")
    out.append('    if (enabled < 0) enabled = getenv("INA_SWIFTUI_TRACE")'
               " != NULL;")
    out.append("    if (!enabled || count++ > 8000) return;")
    out.append('    fprintf(stderr, "[suic] %s\\n", name);')
    out.append("    fflush(stderr);")
    out.append("}")
    out.append("struct InaSuicPairFwd { long x0; long x1; };")
    fn_syms = [s for s, a, _ in rows if "ina_suic_fn_" in a]
    for i, sym in enumerate(fn_syms):
        out.append(f"static struct InaSuicPairFwd ina_suic_fn_{i}(void) "
                   f'{{ ina_suic_trace("{sym}"); '
                   "return (struct InaSuicPairFwd){0, 0}; }")
    out.append("")
    out.append("struct InaSuicDescriptor { void *words[32]; };")
    out.append(f"static struct InaSuicDescriptor "
               f"ina_suic_data[{kind_count['data']}];")
    out.append("")
    ma_syms = [s for s, a, _ in rows if "ina_suic_ma_" in a]
    for i, sym in enumerate(ma_syms):
        out.append(f'static void *ina_suic_ma_{i}(void) '
                   f'{{ return ina_fake_metadata("{sym}"); }}')
    out.append(C_HELPERS)
    real_rows = [(s, r) for s, a, r in rows if r]
    for i, (sym, (kind, params)) in enumerate(real_rows):
        out.append(f"/* real[{kind}] {sym} */")
        out.extend(real_body(sym, kind, params, i, env_slots))
    out.append("")
    out.append("const struct InaSym ina_swiftui_common_symbols[] = {")
    for sym, addr, _real in rows:
        out.append(f'    {{"{sym}", {addr}}},')
    out.append("    {NULL, NULL},")
    out.append("};")
    out.append("const int ina_swiftui_common_symbol_count =")
    out.append("    (int)(sizeof(ina_swiftui_common_symbols) /")
    out.append("          sizeof(ina_swiftui_common_symbols[0])) - 1;")
    out.append("")

    pathlib.Path(args.output).write_text("\n".join(out))
    print(f"catalogs {len(files)} reports, {len(apps_of)} SwiftUI/AppIntents "
          f"missing names, >=2 apps {len(common) + len(truncated)}, "
          f"truncated {len(truncated)}, already bound {already}")
    for s in truncated:
        print(f"  truncated (not emitted): {s}")
    print(f"wrote {args.output}: {len(symbols)} symbols "
          f"({kind_count['data']} data, {kind_count['ma']} Ma, "
          f"{kind_count['real']} real, {kind_count['stub']} stub)")
    for m in sorted(mod_count):
        print(f"  module {m}: {mod_count[m]}")
    print("  real by kind: " + ", ".join(
        f"{k} {real_kinds[k]}" for k in sorted(real_kinds)))


if __name__ == "__main__":
    main()
