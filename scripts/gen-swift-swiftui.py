#!/usr/bin/env python3
"""Generate src/swift_swiftui.c from missing-symbol lists (union).

Clean-room: input is only mangled symbol names guests import
(Feather list + SideStore 0.7.0-alpha SwiftUI list). Every
implementation is ours. No Apple code, headers, or binaries.

Usage:
    scripts/gen-swift-swiftui.py [--input PATH ...] [--output PATH]

--input may repeat; lists are unioned, first-seen order preserved,
duplicates across lists dropped (within one list = error).
Default input: /tmp/feather/miss-swiftui.txt

Buckets:
  data  - descriptor/metadata/witness symbols: distinct zeroed
          static storage (identity only, contents zero).
  Ma    - metadata accessor: ina_fake_metadata(name) (own fake
          metadata with VWT, see swift_stdlib.c).
  real  - REAL table below: small values we can do honestly in our
          own encoding (Color RGBA, Font size/weight/design, enum
          tags, static getters, EnvironmentValues slots, identity
          view modifiers / Binding.animation). NOT Apple's layout.
  stub  - every other function: per-symbol trace trampoline
          (INA_SWIFTUI_TRACE=1 logs name + x0-x8/x20), returns 0.
"""
import argparse
import collections
import pathlib
import re
import struct
import sys

RULES = [
    ("nominal type descriptor (Mn)", "data", lambda s: s.endswith("Mn")),
    ("protocol descriptor (Mp)", "data", lambda s: s.endswith("Mp")),
    ("protocol conformance descriptor (Mc)", "data",
     lambda s: s.endswith("Mc")),
    ("opaque type descriptor (QOMQ)", "data",
     lambda s: s.endswith("QOMQ")),
    ("property descriptor (vpMV)", "data", lambda s: s.endswith("vpMV")),
    ("protocol witness table (WP)", "data", lambda s: s.endswith("WP")),
    ("method descriptor (Tq)", "data", lambda s: s.endswith("Tq")),
    ("associated conformance descriptor (Tn)", "data",
     lambda s: s.endswith("Tn")),
    ("base conformance descriptor (Tb)", "data",
     lambda s: s.endswith("Tb")),
    ("async function pointer (Tu)", "data", lambda s: s.endswith("Tu")),
    ("type metadata (VN)", "data", lambda s: s.endswith("VN")),
    ("metadata accessor (Ma)", "func", lambda s: s.endswith("Ma")),
    ("enum case constructor (FWC)", "func", lambda s: s.endswith("FWC")),
    ("resilient dispatch thunk (Tj)", "func", lambda s: s.endswith("Tj")),
    ("mutable addressor (vM)", "func", lambda s: s.endswith("vM")),
    ("initializer (fC/fc)", "func",
     lambda s: s.endswith("fC") or s.endswith("fc")),
    ("getter (vg/vgZ/ig)", "func",
     lambda s: s.endswith("vg") or s.endswith("vgZ") or s.endswith("ig")),
    ("setter (vs)", "func", lambda s: s.endswith("vs")),
    ("other function/method (F)", "func", lambda s: s.endswith("F")
     or s.endswith("FZ")),
]

MODULE_RE = re.compile(r"^_\$s(\d+)")


def classify(sym):
    for category, kind, test in RULES:
        if test(sym):
            return category, kind
    raise ValueError(f"unclassified symbol (no suffix rule matched): {sym}")


def module_of(sym):
    m = MODULE_RE.match(sym)
    if m:
        n = int(m.group(1))
        return sym[m.end():m.end() + n]
    # Extension symbols, e.g. _$sSM7SwiftUIE... (MutableCollection
    # extension in SwiftUI) and _$sSi7SwiftUI... (Int conformance).
    if "7SwiftUI" in sym:
        return "SwiftUI(ext)"
    raise ValueError(f"not a Swift mangled symbol: {sym}")


def tag_of(sym):
    """Stable distinct small tag per symbol (FNV-1a, low 31 bits)."""
    h = 2166136261
    for b in sym.encode():
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return (h & 0x7FFFFFFF) | 1


def dbits(x):
    return struct.unpack("<q", struct.pack("<d", x))[0]


# ---------------------------------------------------------------------------
# REAL implementations, our own value encoding (documented in the
# generated header). Kinds:
#   color r g b a        - 4 doubles RGBA into sret, tag in x0
#   color_white          - Color(white:opacity:): gray from d0, alpha d1
#   font size weight design style - words {size-bits,weight,design,style}
#   font_system          - Font.system(size:weight:design:): size=d0
#   font_textstyle       - Font.system(_:design:): style=a0, design=a1
#   font_modify design   - Font.monospaced()/monospacedDigit()/weight(_:)
#   weight value         - Font.Weight static: double value in sret/x0
#   unitpoint x y        - 2 doubles into sret
#   tag                  - distinct stable tag in sret[0]/x0 (enum cases,
#                          static getters: identity is the semantics)
#   rawvalue             - init(rawValue:): identity store of a0
#   env_get slot default - EnvironmentValues slot (global, see header)
#   env_set slot         - store a0 (+d0) into slot
#   env_get_d slot def   - CGFloat slot, returns double bits in x0/sret
#   env_set_d slot       - store d0
#   env_binding slot     - Binding token = &slot (presentationMode)
#   identity             - view modifier / Binding.animation / Text
#                          transform: modifier dropped, self (x20)
#                          copied to sret / returned unchanged
#   anim_delay           - Animation.delay: {tag, delay-bits}
#   anim_spring          - interactiveSpring: {tag,response,damping,blend}
#   ctor_zero            - large view constructor: zero 32B sret + tag,
#                          so guest never reads uninitialised stack
# Only symbols present in the input are emitted; REAL entries absent
# from every input are reported, not an error (lists differ per app).
# ---------------------------------------------------------------------------
_S = "_$s7SwiftUI"
REAL = {
    # Color static palette (our sRGB values, alpha 1)
    f"{_S}5ColorV4blueACvgZ": ("color", (0.0, 0.478, 1.0, 1.0)),
    f"{_S}5ColorV4cyanACvgZ": ("color", (0.0, 0.78, 0.87, 1.0)),
    f"{_S}5ColorV4tealACvgZ": ("color", (0.188, 0.69, 0.78, 1.0)),
    f"{_S}5ColorV6indigoACvgZ": ("color", (0.345, 0.337, 0.839, 1.0)),
    f"{_S}5ColorV6purpleACvgZ": ("color", (0.686, 0.322, 0.871, 1.0)),
    f"{_S}5ColorV_5white7opacityA2C13RGBColorSpaceO_S2dtcfC":
        ("color_white", ()),
    f"{_S}5ColorV13RGBColorSpaceO10sRGBLinearyA2EmFWC": ("tag", ()),
    # Font: sizes are the public default Dynamic Type point sizes
    f"{_S}4FontV6title3ACvgZ": ("font", (20.0, 0, 0, 7)),
    f"{_S}4FontV8caption2ACvgZ": ("font", (11.0, 0, 0, 11)),
    f"{_S}4FontV6system4size6weight6designAC12CoreGraphics7CGFloatV_AC6WeightVAC6DesignOtFZ":
        ("font_system", ()),
    f"{_S}4FontV6system_6designA2C9TextStyleO_AC6DesignOtFZ":
        ("font_textstyle", ()),
    f"{_S}4FontV10monospacedACyF": ("font_modify", (3,)),
    f"{_S}4FontV15monospacedDigitACyF": ("font_modify", (4,)),
    f"{_S}4FontV6weightyA2C6WeightVF": ("font_modify", (0,)),
    f"{_S}4FontV6WeightV5lightAEvgZ": ("weight", (-0.4,)),
    f"{_S}4FontV6WeightV6mediumAEvgZ": ("weight", (0.23,)),
    f"{_S}4FontV6WeightV7regularAEvgZ": ("weight", (0.0,)),
    f"{_S}4FontV6DesignO10monospacedyA2EmFWC": ("tag", ()),
    f"{_S}4FontV6DesignO7defaultyA2EmFWC": ("tag", ()),
    f"{_S}4FontV6DesignO7roundedyA2EmFWC": ("tag", ()),
    f"{_S}4FontV9TextStyleO11subheadlineyA2EmFWC": ("tag", ()),
    f"{_S}4FontV9TextStyleO4bodyyA2EmFWC": ("tag", ()),
    f"{_S}4FontV9TextStyleO7captionyA2EmFWC": ("tag", ()),
    f"{_S}4FontV9TextStyleO8caption2yA2EmFWC": ("tag", ()),
    # Enum cases / static getters: distinct identity tag
    f"{_S}11ControlSizeO5smallyA2CmFWC": ("tag", ()),
    f"{_S}13KeyEquivalentV6returnACvgZ": ("tag", ()),
    f"{_S}14EventModifiersV5shiftACvgZ": ("tag", ()),
    f"{_S}14EventModifiersV7commandACvgZ": ("tag", ()),
    f"{_S}14EventModifiersV8rawValueACSi_tcfC": ("rawvalue", ()),
    f"{_S}4AxisO3SetV8rawValueAEs4Int8V_tcfC": ("rawvalue", ()),
    f"{_S}4EdgeO3SetV7leadingAEvgZ": ("tag", ()),
    f"{_S}4EdgeO3SetV8trailingAEvgZ": ("tag", ()),
    f"{_S}17VerticalAlignmentV3topACvgZ": ("tag", ()),
    f"{_S}9AlignmentV3topACvgZ": ("tag", ()),
    f"{_S}18PresentationDetentV5largeACvgZ": ("tag", ()),
    f"{_S}8MaterialV7regularACvgZ": ("tag", ()),
    f"{_S}9AnimationV9easeInOutACvgZ": ("tag", ()),
    f"{_S}25MatchedGeometryPropertiesV5frameACvgZ": ("tag", ()),
    f"{_S}20SearchFieldPlacementV30NavigationBarDrawerDisplayModeV9automaticAEvgZ":
        ("tag", ()),
    f"{_S}4TextV14TruncationModeO6middleyA2EmFWC": ("tag", ()),
    f"{_S}5ImageV5ScaleO5largeyA2EmFWC": ("tag", ()),
    f"{_S}5ImageV5ScaleO6mediumyA2EmFWC": ("tag", ()),
    f"{_S}5AlertV6ButtonV6cancelyAEyycSgFZ": ("tag", ()),
    f"{_S}9UnitPointV10topLeadingACvgZ": ("unitpoint", (0.0, 0.0)),
    f"{_S}9UnitPointV14bottomTrailingACvgZ": ("unitpoint", (1.0, 1.0)),
    f"{_S}9AnimationV5delayyACSdF": ("anim_delay", ()),
    f"{_S}9AnimationV17interactiveSpring8response15dampingFraction13blendDurationACSd_S2dtFZ":
        ("anim_spring", ()),
    # EnvironmentValues: one global slot per key (single environment;
    # per-instance storage is not modelled -- see generated header).
    f"{_S}17EnvironmentValuesV10imageScaleAA5ImageV0F0Ovg":
        ("env_get", (0, 2)),
    f"{_S}17EnvironmentValuesV10imageScaleAA5ImageV0F0Ovs":
        ("env_set", (0,)),
    f"{_S}17EnvironmentValuesV11controlSizeAA07ControlF0Ovg":
        ("env_get", (1, 2)),
    f"{_S}17EnvironmentValuesV11controlSizeAA07ControlF0Ovs":
        ("env_set", (1,)),
    f"{_S}17EnvironmentValuesV14truncationModeAA4TextV010TruncationF0Ovg":
        ("env_get", (2, 3)),
    f"{_S}17EnvironmentValuesV14truncationModeAA4TextV010TruncationF0Ovs":
        ("env_set", (2,)),
    f"{_S}17EnvironmentValuesV9tintColorAA0F0VSgvg": ("env_get", (3, 0)),
    f"{_S}17EnvironmentValuesV9tintColorAA0F0VSgvs": ("env_set", (3,)),
    f"{_S}17EnvironmentValuesV18minimumScaleFactor12CoreGraphics7CGFloatVvg":
        ("env_get_d", (4, 1.0)),
    f"{_S}17EnvironmentValuesV18minimumScaleFactor12CoreGraphics7CGFloatVvs":
        ("env_set_d", (4,)),
    f"{_S}17EnvironmentValuesV16presentationModeAA7BindingVyAA012PresentationF0VGvg":
        ("env_binding", (5,)),
    # Binding.animation: same binding, animation dropped
    f"{_S}7BindingV9animationyACyxGAA9AnimationVSgF": ("identity", ()),
    # Text transforms: text preserved, styling dropped
    f"{_S}4TextV6italicACyF": ("identity", ()),
    f"{_S}4TextV8trackingyAC12CoreGraphics7CGFloatVF": ("identity", ()),
    f"{_S}4TextV1poiyA2C_ACtFZ": ("identity", ()),
}
# Identity view modifiers (modifier dropped, view preserved) and
# large-view constructors (zeroed sret + tag): matched by substring
# so the table stays readable; each match is asserted unique-ish by
# counting in the generated header.
IDENTITY_SUBSTR = [
    "4ViewPAAE10background_", "4ViewPAAE10searchable",
    "4ViewPAAE12contentShape", "4ViewPAAE12fileImporter",
    "4ViewPAAE13textSelection", "4ViewPAAE14textFieldStyle",
    "4ViewPAAE16keyboardShortcut", "4ViewPAAE18navigationBarItems",
    "4ViewPAAE18navigationBarTitle", "4ViewPAAE21disableAutocorrection",
    "4ViewPAAE21matchedGeometryEffect",
    "4ViewPAAE22multilineTextAlignment",
    "4ViewPAAE26interactiveDismissDisabled", "4ViewPAAE5alert",
    "4ViewPAAE5frame", "4ViewPAAE6hidden", "4ViewPAAE7overlay",
    "4ViewPAAE7padding", "22UIHostingConfigurationV10background",
    "22UIHostingConfigurationV7margins",
]
CTOR_ZERO_SUBSTR = [
    "10TextEditorV4text", "14NavigationViewV7content",
    "15DisclosureGroupV7content", "14RadialGradientV8gradient",
    "16ToolbarItemGroupV9placement", "12ProgressViewV",
    "4GridV9alignment", "4LinkV11destination", "4MenuV7content",
    "4MenuV_7content", "6HStackV9alignment", "6VStackV9alignment",
    "7GridRowV9alignment", "5AlertV5title", "4PathV",
    "10FocusStateVACySbGyc",
]


def real_of(sym):
    if sym in REAL:
        return REAL[sym]
    if any(p in sym for p in IDENTITY_SUBSTR) and not sym.endswith("QOMQ"):
        return ("identity", ())
    if any(p in sym for p in CTOR_ZERO_SUBSTR) and (
            sym.endswith("fC") or sym.endswith("fc")):
        return ("ctor_zero", ())
    return None


C_HELPERS = r'''
/* ---- real small-value implementations (our own encoding) ----
   Swift arm64: indirect result in x8, self/context in x20. Capture
   both before any call. Values are written as up to 4 words into
   the sret buffer (when present and 8-aligned) and mirrored in
   x0/x1. This encoding is ours, not Apple's struct layout: it
   preserves identity/distinctness and the documented payload
   (RGBA, font size, unit point, env slot), nothing more. */
#include <string.h>
struct InaSuiPair { long x0; long x1; };
static void ina_sui_put(void *sret, long w0, long w1, long w2, long w3) {
    long *p = (long *)sret;
    if (!p || ((unsigned long)p & 7UL)) return;
    p[0] = w0; p[1] = w1; p[2] = w2; p[3] = w3;
}
static long ina_sui_dbits(double d) { long v; memcpy(&v, &d, 8); return v; }
/* EnvironmentValues slots: one global environment (see header). */
static long ina_sui_env[8];
static double ina_sui_env_d[8];
static int ina_sui_env_set_[8];
#if defined(__aarch64__)
#define INA_SUI_CAPTURE \
    void *ina_sret; void *ina_self; \
    __asm__ volatile("mov %0, x8" : "=r"(ina_sret)); \
    __asm__ volatile("mov %0, x20" : "=r"(ina_self))
#else
/* Host (x86_64) build is link-check only: no sret/self registers. */
#define INA_SUI_CAPTURE void *ina_sret = NULL; void *ina_self = NULL
#endif
'''


def real_body(sym, kind, params, idx):
    tag = tag_of(sym)
    name = f"ina_sui_real_{idx}"
    sig = (f"static struct InaSuiPair {name}(long a0, long a1, long a2, "
           f"long a3, double d0, double d1, double d2)")
    lines = [sig + " {"]
    lines.append("    INA_SUI_CAPTURE; (void)ina_sret; (void)ina_self; (void)a2;"
                 " (void)a3; (void)d2;")
    if kind == "color":
        r, g, b, a = params
        lines.append(
            f"    ina_sui_put(ina_sret, ina_sui_dbits({r}), "
            f"ina_sui_dbits({g}), ina_sui_dbits({b}), ina_sui_dbits({a}));")
        lines.append(f"    (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, 0}};")
    elif kind == "color_white":
        lines.append("    ina_sui_put(ina_sret, ina_sui_dbits(d0),"
                     " ina_sui_dbits(d0), ina_sui_dbits(d0),"
                     " ina_sui_dbits(d1));")
        lines.append("    (void)a0; (void)a1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, 0}};")
    elif kind == "font":
        size, weight, design, style = params
        lines.append(
            f"    ina_sui_put(ina_sret, ina_sui_dbits({size}), {weight}L,"
            f" {design}L, {style}L);")
        lines.append("    (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, 0}};")
    elif kind == "font_system":
        lines.append("    ina_sui_put(ina_sret, ina_sui_dbits(d0), a0, a1,"
                     " 0); (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, 0}};")
    elif kind == "font_textstyle":
        lines.append("    ina_sui_put(ina_sret, 0, 0, a1, a0);"
                     " (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, 0}};")
    elif kind == "font_modify":
        (design,) = params
        lines.append(
            f"    ina_sui_put(ina_sret, (long)ina_self, a0, {design}L,"
            f" {tag}L); (void)a1; (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, a0}};")
    elif kind == "weight":
        (v,) = params
        lines.append(
            f"    ina_sui_put(ina_sret, ina_sui_dbits({v}), {tag}L, 0, 0);")
        lines.append("    (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append(
            f"    return (struct InaSuiPair){{ina_sui_dbits({v}), {tag}L}};")
    elif kind == "unitpoint":
        x, y = params
        lines.append(
            f"    ina_sui_put(ina_sret, ina_sui_dbits({x}),"
            f" ina_sui_dbits({y}), {tag}L, 0);")
        lines.append("    (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, 0}};")
    elif kind == "tag":
        lines.append(
            f"    ina_sui_put(ina_sret, {tag}L, 0, 0, 0);"
            " (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, 0}};")
    elif kind == "rawvalue":
        lines.append(
            f"    ina_sui_put(ina_sret, a0, {tag}L, 0, 0);"
            " (void)a1; (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{a0, {tag}L}};")
    elif kind == "env_get":
        slot, default = params
        lines.append(
            f"    long v = ina_sui_env_set_[{slot}] ? ina_sui_env[{slot}]"
            f" : {default}L;")
        lines.append(
            f"    ina_sui_put(ina_sret, v, {tag}L, 0, 0);"
            " (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{v, {tag}L}};")
    elif kind == "env_set":
        (slot,) = params
        lines.append(
            f"    ina_sui_env[{slot}] = a0; ina_sui_env_d[{slot}] = d0;"
            f" ina_sui_env_set_[{slot}] = 1; (void)a1; (void)d1;")
        lines.append("    return (struct InaSuiPair){0, 0};")
    elif kind == "env_get_d":
        slot, default = params
        lines.append(
            f"    double v = ina_sui_env_set_[{slot}] ? ina_sui_env_d[{slot}]"
            f" : {default};")
        lines.append(
            "    ina_sui_put(ina_sret, ina_sui_dbits(v), 0, 0, 0);"
            " (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append(
            "    return (struct InaSuiPair){ina_sui_dbits(v), 0};")
    elif kind == "env_set_d":
        (slot,) = params
        lines.append(
            f"    ina_sui_env_d[{slot}] = d0;"
            f" ina_sui_env_set_[{slot}] = 1; (void)a0; (void)a1; (void)d1;")
        lines.append("    return (struct InaSuiPair){0, 0};")
    elif kind == "env_binding":
        (slot,) = params
        lines.append(
            f"    ina_sui_put(ina_sret, (long)&ina_sui_env[{slot}],"
            f" {tag}L, 0, 0); (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append(
            f"    return (struct InaSuiPair){{(long)&ina_sui_env[{slot}],"
            f" {tag}L}};")
    elif kind == "identity":
        lines.append(
            "    if (ina_sret && ina_self &&"
            " !((unsigned long)ina_sret & 7UL) &&"
            " !((unsigned long)ina_self & 7UL) && ina_sret != ina_self)"
            " memcpy(ina_sret, ina_self, 32);")
        lines.append("    (void)a0; (void)a1; (void)d0; (void)d1;")
        lines.append(
            "    return (struct InaSuiPair){(long)ina_self, 0};")
    elif kind == "anim_delay":
        lines.append(
            f"    ina_sui_put(ina_sret, {tag}L, ina_sui_dbits(d0), 0, 0);"
            " (void)a0; (void)a1; (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, 0}};")
    elif kind == "anim_spring":
        lines.append(
            f"    ina_sui_put(ina_sret, {tag}L, ina_sui_dbits(d0),"
            " ina_sui_dbits(d1), ina_sui_dbits(d2)); (void)a0; (void)a1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, 0}};")
    elif kind == "ctor_zero":
        lines.append(
            f"    ina_sui_put(ina_sret, {tag}L, a0, a1, 0);"
            " (void)d0; (void)d1;")
        lines.append(f"    return (struct InaSuiPair){{{tag}L, 0}};")
    else:
        raise ValueError(f"unknown real kind {kind}")
    lines.append("}")
    return lines


def main():
    repo = pathlib.Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--input", action="append", default=[])
    ap.add_argument("--output", default=str(repo / "src" / "swift_swiftui.c"))
    args = ap.parse_args()
    inputs = args.input or ["/tmp/feather/miss-swiftui.txt"]

    symbols, seen = [], set()
    for path in inputs:
        lst = [ln.strip() for ln in
               pathlib.Path(path).read_text().splitlines() if ln.strip()]
        if not lst:
            sys.exit(f"error: input symbol list is empty: {path}")
        dupes = [s for s, c in collections.Counter(lst).items() if c > 1]
        if dupes:
            sys.exit(f"error: duplicate symbols in {path}: {dupes}")
        for s in lst:
            if s not in seen:
                seen.add(s)
                symbols.append(s)
    bad = [s for s in symbols if not re.fullmatch(r"[A-Za-z0-9_$]+", s)]
    if bad:
        sys.exit(f"error: symbols outside safe charset: {bad}")

    rows, cat_count, kind_count, mod_count = [], collections.Counter(), \
        collections.Counter(), collections.Counter()
    data_index = fn_index = ma_index = real_index = 0
    real_kinds = collections.Counter()
    for sym in symbols:
        category, kind = classify(sym)
        cat_count[category] += 1
        mod_count[module_of(sym)] += 1
        real = real_of(sym) if kind == "func" and not sym.endswith("Ma") \
            else None
        if kind == "data":
            addr = f"(void *)&ina_swift_swiftui_data[{data_index}]"
            data_index += 1
            kind_count["data"] += 1
        elif sym.endswith("Ma"):
            addr = f"(void *)ina_sui_ma_{ma_index}"
            ma_index += 1
            kind_count["ma"] += 1
        elif real:
            addr = f"(void *)ina_sui_real_{real_index}"
            real_index += 1
            kind_count["real"] += 1
            real_kinds[real[0]] += 1
        else:
            addr = f"(void *)ina_sui_fn_{fn_index}"
            fn_index += 1
            kind_count["stub"] += 1
        rows.append((sym, addr, real))
    absent_real = [s for s in REAL if s not in seen]

    out = []
    out.append("/* GENERATED by scripts/gen-swift-swiftui.py -- do not edit.")
    out.append("   Regenerate: scripts/gen-swift-swiftui.py \\")
    for p in inputs:
        out.append(f"       --input {p} \\")
    out[-1] = out[-1].rstrip(" \\")
    out.append(" *")
    out.append(" * Clean-room SwiftUI / PhotosUI / Observation surface")
    out.append(" * (plus a few CoreAudio symbols in the same lists).")
    out.append(" * No Apple code, headers, or binaries.")
    out.append(" *")
    out.append(" * HONEST LIMITS, by design:")
    out.append(" * - Descriptor/metadata/witness symbols: distinct")
    out.append(" *   zeroed static storage (identity only, no flags,")
    out.append(" *   fields, requirements, or witness entries).")
    out.append(" * - Metadata accessors (Ma): ina_fake_metadata() --")
    out.append(" *   our fake metadata/VWT, not Apple's layout.")
    out.append(" * - Real small values (Color/Font/enum tags/static")
    out.append(" *   getters/EnvironmentValues/identity modifiers): our")
    out.append(" *   own encoding in <=4 sret words + x0/x1, preserving")
    out.append(" *   distinctness and the documented payload only.")
    out.append(" *   EnvironmentValues is ONE global slot per key, not")
    out.append(" *   per-instance; identity modifiers drop the modifier")
    out.append(" *   and preserve the view; ctor_zero constructors get")
    out.append(" *   a zeroed 32-byte sret + tag, no stored arguments")
    out.append(" *   beyond a0/a1. None of this renders anything.")
    out.append(" * - Every other function: per-symbol trace trampoline")
    out.append(" *   (INA_SWIFTUI_TRACE=1) returning 0/NULL. It builds")
    out.append(" *   no view and stores no state.")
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
    out.append("/* Per-symbol trace stubs (INA_SWIFTUI_TRACE=1): log name +")
    out.append("   x0-x8/x20, return 0/NULL. */")
    out.append("#include <stdio.h>")
    out.append("#include <stdlib.h>")
    out.append("void ina_sui_trace_log(const char *name, void **regs) {")
    out.append("    static int enabled = -1;")
    out.append("    static int count = 0;")
    out.append('    if (enabled < 0) enabled = getenv("INA_SWIFTUI_TRACE")'
               " != NULL;")
    out.append("    if (!enabled || count++ > 8000) return;")
    out.append('    fprintf(stderr, "[sui] %s x0=%p x1=%p x2=%p x3=%p'
               ' x4=%p x5=%p x6=%p x7=%p x8=%p x20=%p\\n",')
    out.append("            name, regs[0], regs[1], regs[2], regs[3],"
               " regs[4], regs[5],")
    out.append("            regs[6], regs[7], regs[8], regs[9]);")
    out.append("    fflush(stderr);")
    out.append("}")
    fn_syms = [s for s, a, _ in rows if "ina_sui_fn_" in a]
    out.append("#if defined(__aarch64__)")
    out.append("__asm__(")
    out.append('    ".text\\n"')
    out.append('    ".globl ina_sui_trace_trampoline\\n"')
    out.append('    "ina_sui_trace_trampoline:\\n"')
    out.append('    " stp x29, x30, [sp, #-0x70]!\\n"')
    out.append('    " stp x0, x1, [sp, #0x10]\\n"')
    out.append('    " stp x2, x3, [sp, #0x20]\\n"')
    out.append('    " stp x4, x5, [sp, #0x30]\\n"')
    out.append('    " stp x6, x7, [sp, #0x40]\\n"')
    out.append('    " stp x8, x20, [sp, #0x50]\\n"')
    out.append('    " mov x0, x16\\n"')
    out.append('    " add x1, sp, #0x10\\n"')
    out.append('    " bl ina_sui_trace_log\\n"')
    out.append('    " ldp x29, x30, [sp], #0x70\\n"')
    out.append('    " mov x0, #0\\n"')
    out.append('    " mov x1, #0\\n"')
    out.append('    " ret\\n");')
    for i, sym in enumerate(fn_syms):
        # C declaration for the asm-defined global; without it the
        # symbol table reference is undeclared on aarch64.
        out.append(f"extern long ina_sui_fn_{i}(void);")
        out.append(
            f'__asm__(".text\\n.globl ina_sui_fn_{i}\\nina_sui_fn_{i}:\\n"'
            f'" adrp x16, .Lina_sui_name_{i}\\n"'
            f'" add x16, x16, :lo12:.Lina_sui_name_{i}\\n"'
            f'" b ina_sui_trace_trampoline\\n"'
            f'".section .rodata\\n.Lina_sui_name_{i}: .asciz \\"{sym}\\"\\n'
            f'.text\\n");')
    out.append("#else")
    for i in range(len(fn_syms)):
        out.append(f"static long ina_sui_fn_{i}(void) {{ return 0; }}")
    out.append("#endif")
    out.append("")
    out.append("struct InaSwiftDescriptor { void *words[32]; };")
    out.append(f"static struct InaSwiftDescriptor "
               f"ina_swift_swiftui_data[{kind_count['data']}];")
    out.append("")
    ma_syms = [s for s, a, _ in rows if "ina_sui_ma_" in a]
    for i, sym in enumerate(ma_syms):
        out.append(f'static void *ina_sui_ma_{i}(void) '
                   f'{{ return ina_fake_metadata("{sym}"); }}')
    out.append(C_HELPERS)
    real_rows = [(s, r) for s, a, r in rows if r]
    for i, (sym, (kind, params)) in enumerate(real_rows):
        out.append(f"/* real[{kind}] {sym} */")
        out.extend(real_body(sym, kind, params, i))
    out.append("")
    out.append("const struct InaSym ina_swift_swiftui_symbols[] = {")
    for sym, addr, _real in rows:
        out.append(f'    {{"{sym}", {addr}}},')
    out.append("    {NULL, NULL},")
    out.append("};")
    out.append("const int ina_swift_swiftui_symbol_count =")
    out.append("    (int)(sizeof(ina_swift_swiftui_symbols) /")
    out.append("          sizeof(ina_swift_swiftui_symbols[0])) - 1;")
    out.append("")

    pathlib.Path(args.output).write_text("\n".join(out))
    print(f"wrote {args.output}: {len(symbols)} symbols "
          f"({kind_count['data']} data, {kind_count['ma']} Ma, "
          f"{kind_count['real']} real, {kind_count['stub']} stub)")
    for m in sorted(mod_count):
        print(f"  module {m}: {mod_count[m]}")
    print("  real by kind: " + ", ".join(
        f"{k} {real_kinds[k]}" for k in sorted(real_kinds)))
    if absent_real:
        print(f"  REAL entries not in input ({len(absent_real)}): "
              + ", ".join(absent_real))


if __name__ == "__main__":
    main()
