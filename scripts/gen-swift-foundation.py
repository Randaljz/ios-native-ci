#!/usr/bin/env python3
"""Generate src/swift_foundation.c from embedded + missing-symbol lists.

Clean-room: the input is only a list of mangled Swift symbol names
(Foundation/UIKit/AppIntents/Intents/WidgetKit/UniformTypeIdentifiers
plus the older CoreFoundation/Darwin/os surface, as imported by a
guest); every implementation below is ours. No Apple code, headers
or bytes.

Usage:
    scripts/gen-swift-foundation.py [INPUT] [OUTPUT]
INPUT may be omitted or "-": regenerate from the embedded lists only
(BASELINE_SYMBOLS + SIDESTORE_LANE_SYMBOLS). INPUT may also be an
ipa-test report.json (missing_names is filtered to this lane's
modules) or a plain one-symbol-per-line list. Either way the input is
UNIONED with the embedded lists, in embedded-then-input order, so
regenerating from a narrower list can never unbind a symbol another
guest already relies on (e.g. Feather missing=0 must stay 0).
OUTPUT defaults to <repo>/src/swift_foundation.c.
Deterministic: same input -> byte-identical output (no timestamps).
"""
import collections
import json
import re
import sys
from pathlib import Path

# Mangling-suffix categories. Descriptor suffixes are DATA in Swift
# (protocol/nominal/conformance/associated-type descriptors, type
# metadata, lazy witness-table cache, property descriptor), so they
# get a static descriptor object, never a function. "Ma" is a metadata
# accessor FUNCTION returning a descriptor. Everything else is a
# function. Order matters: longest/most specific suffix first.
# (suffix, C enum name, label); enum names spelled out because
# upper-casing would collide Tl (associated type) with TL (lazy cache).
DESCRIPTOR_KINDS = [
    ("vpMV", "VPMV", "property descriptor"),
    ("QOMQ", "QOMQ", "opaque type descriptor"),
    ("Mp", "MP", "protocol descriptor"),
    ("Tl", "TL_ASSOC", "associated type descriptor"),
    ("Tb", "TB", "base conformance descriptor"),
    ("Tn", "TN", "associated conformance descriptor"),
    ("Mn", "MN", "nominal type descriptor"),
    ("Mf", "MF", "full type metadata"),
    ("Mc", "MC", "protocol conformance descriptor"),
    ("TL", "TL_LAZY", "lazy protocol witness table cache"),
    ("WP", "WP", "protocol witness table"),
    ("Tq", "TQ", "method descriptor"),
    ("Tu", "TU", "async function pointer"),
    ("N", "N", "type metadata"),
]
KIND_ENUM = {suffix: enum for suffix, enum, _ in DESCRIPTOR_KINDS}

# The few functions that are trivially real: public ABI constants
# (Darwin/POSIX, Cocoa/URL error codes, JSONEncoder.OutputFormatting
# raw values, NSNotFound), errno, stdio streams, and the AppIntent
# protocol-extension Bool defaults (openAppWhenRun=false,
# isDiscoverable=true). Exact mangled name -> C body returning one
# integer word (the whole value for these types). All other
# functions are documented zero-returning stubs (see generated
# header); no wider Foundation/UIKit/AppIntents semantics claimed.
REAL_BODIES = {
    "_$s6Darwin10TIOCGWINSZSuvg": "return 0x40087468L; /* _IOR('t',19,winsize) */",
    "_$s6Darwin5errnos5Int32Vvg": "return errno;",
    "_$s6Darwin5errnos5Int32Vvs": "errno = (int)a0; return 0;",
    "_$s6Darwin5noErrs5Int32Vvg": "return 0;",
    "_$s6Darwin6S_IFMTs6UInt16Vvg": "return 0170000;",
    "_$s6Darwin6stderrSpySo7__sFILEVGvg": "return (long)(void *)stderr;",
    "_$s6Darwin6stdoutSpySo7__sFILEVGvg": "return (long)(void *)stdout;",
    "_$s6Darwin7SIG_IGNyys5Int32VXCvg": "return 1; /* (sighandler_t)1 */",
    "_$s6Darwin7S_IFBLKs6UInt16Vvg": "return 0060000;",
    "_$s6Darwin7S_IFCHRs6UInt16Vvg": "return 0020000;",
    "_$s6Darwin7S_IFDIRs6UInt16Vvg": "return 0040000;",
    "_$s6Darwin7S_IFIFOs6UInt16Vvg": "return 0010000;",
    "_$s6Darwin7S_IFLNKs6UInt16Vvg": "return 0120000;",
    "_$s6Darwin7S_IFREGs6UInt16Vvg": "return 0100000;",
    "_$s6Darwin7S_IFWHTs6UInt16Vvg": "return 0160000;",
    "_$s6Darwin7S_IRGRPs6UInt16Vvg": "return 0000040;",
    "_$s6Darwin7S_IROTHs6UInt16Vvg": "return 0000004;",
    "_$s6Darwin7S_IRUSRs6UInt16Vvg": "return 0000400;",
    "_$s6Darwin7S_IWUSRs6UInt16Vvg": "return 0000200;",
    "_$s6Darwin8S_IFSOCKs6UInt16Vvg": "return 0140000;",
    # NSNotFound == NSIntegerMax.
    "_$s10Foundation10NSNotFoundSivg": "return LONG_MAX;",
    # CocoaError.Code raw values (NSCocoaErrorDomain codes).
    "_$s10Foundation10CocoaErrorV4CodeV14fileNoSuchFileAEvgZ": "return 4;",
    "_$s10Foundation10CocoaErrorV4CodeV16fileReadTooLargeAEvgZ": "return 263;",
    "_$s10Foundation10CocoaErrorV4CodeV18fileReadNoSuchFileAEvgZ": "return 260;",
    "_$s10Foundation10CocoaErrorV4CodeV19fileWriteFileExistsAEvgZ": "return 516;",
    "_$s10Foundation10CocoaErrorV4CodeV20fileReadNoPermissionAEvgZ": "return 257;",
    "_$s10Foundation10CocoaErrorV4CodeV23fileReadInvalidFileNameAEvgZ": "return 258;",
    # URLError.Code raw values (NSURLErrorDomain codes).
    "_$s10Foundation8URLErrorV4CodeV14cannotFindHostAEvgZ": "return -1003;",
    "_$s10Foundation8URLErrorV4CodeV16fileDoesNotExistAEvgZ": "return -1100;",
    "_$s10Foundation8URLErrorV4CodeV23noPermissionsToReadFileAEvgZ": "return -1102;",
    "_$s10Foundation8URLErrorV4CodeV8timedOutAEvgZ": "return -1001;",
    # JSONEncoder.OutputFormatting OptionSet raw values.
    "_$s10Foundation11JSONEncoderC16OutputFormattingV10sortedKeysAEvgZ": "return 1L << 1;",
    "_$s10Foundation11JSONEncoderC16OutputFormattingV13prettyPrintedAEvgZ": "return 1L << 0;",
    "_$s10Foundation11JSONEncoderC16OutputFormattingV22withoutEscapingSlashesAEvgZ": "return 1L << 3;",
    # AppIntent protocol-extension defaults.
    "_$s10AppIntents0A6IntentPAAE04openA7WhenRunSbvgZ": "return 0; /* false */",
    "_$s10AppIntents0A6IntentPAAE14isDiscoverableSbvgZ": "return 1; /* true */",
}

# Real functions returning a Double (FP return register, so the
# integer stub shape would leave it unset). Exact name -> C body.
REAL_DOUBLE_BODIES = {
    # Date.timeIntervalSinceReferenceDate: seconds since
    # 2001-01-01T00:00:00Z (978307200 Unix time), wall clock.
    "_$s10Foundation4DateV026timeIntervalSinceReferenceB0SdvgZ":
        "return (double)time(NULL) - 978307200.0;",
}

# Modules this lane owns when filtering an ipa-test report.json.
LANE_MODULES = {"Foundation", "UIKit", "AppIntents", "Intents",
                "WidgetKit", "UniformTypeIdentifiers"}


def module_of(sym):
    """First mangled component, or None for non-Swift / shorthand."""
    m = re.match(r"_\$s(\d+)", sym)
    if not m:
        return None
    return sym[m.end():m.end() + int(m.group(1))]


# Embedded symbol lists (mangled names only, from guest import tables;
# no Apple code/bytes). Regeneration unions these with any input, so a
# symbol once bound is never dropped by a later, narrower missing list.

# Feather-era surface already bound before the SideStore lane (464).
BASELINE_SYMBOLS = (
    "_$s10Foundation10CocoaErrorV11errorDomainSSvgZ",
    "_$s10Foundation10CocoaErrorV14fileNoSuchFileAC4CodeVvgZ",
    "_$s10Foundation10CocoaErrorV4CodeV8rawValueSivg",
    "_$s10Foundation10CocoaErrorV4CodeVMa",
    "_$s10Foundation10URLRequestV11cachePolicySo017NSURLRequestCacheD0Vvg",
    "_$s10Foundation10URLRequestV19_bridgeToObjectiveCSo12NSURLRequestCyF",
    "_$s10Foundation10URLRequestV19allHTTPHeaderFieldsSDyS2SGSgvg",
    "_$s10Foundation10URLRequestV19allHTTPHeaderFieldsSDyS2SGSgvs",
    "_$s10Foundation10URLRequestV20allowsCellularAccessSbvg",
    "_$s10Foundation10URLRequestV36_unconditionallyBridgeFromObjectiveCyACSo12NSURLRequestCSgFZ",
    "_$s10Foundation10URLRequestV3url11cachePolicy15timeoutIntervalAcA3URLV_So017NSURLRequestCacheE0VSdtcfC",
    "_$s10Foundation10URLRequestV3urlAA3URLVSgvg",
    "_$s10Foundation10URLRequestVMa",
    "_$s10Foundation10URLRequestVMn",
    "_$s10Foundation10URLRequestVs23CustomStringConvertibleAAMc",
    "_$s10Foundation11FormatStylePA2A4DateV08RelativebC0VRszrlE8relative12presentation05unitsC0A2G12PresentationV_AG05UnitsC0VtFZ",
    "_$s10Foundation11JSONDecoderC11allowsJSON5SbvgTj",
    "_$s10Foundation11JSONDecoderC11allowsJSON5SbvsTj",
    "_$s10Foundation11JSONDecoderC19KeyDecodingStrategyOMa",
    "_$s10Foundation11JSONDecoderC19KeyDecodingStrategyOMn",
    "_$s10Foundation11JSONDecoderC19keyDecodingStrategyAC03KeydE0OvgTj",
    "_$s10Foundation11JSONDecoderC19keyDecodingStrategyAC03KeydE0OvsTj",
    "_$s10Foundation11JSONDecoderC20DataDecodingStrategyOMa",
    "_$s10Foundation11JSONDecoderC20DataDecodingStrategyOMn",
    "_$s10Foundation11JSONDecoderC20DateDecodingStrategyO7iso8601yA2EmFWC",
    "_$s10Foundation11JSONDecoderC20DateDecodingStrategyOMa",
    "_$s10Foundation11JSONDecoderC20DateDecodingStrategyOMn",
    "_$s10Foundation11JSONDecoderC20dataDecodingStrategyAC04DatadE0OvgTj",
    "_$s10Foundation11JSONDecoderC20dataDecodingStrategyAC04DatadE0OvsTj",
    "_$s10Foundation11JSONDecoderC20dateDecodingStrategyAC04DatedE0OvgTj",
    "_$s10Foundation11JSONDecoderC20dateDecodingStrategyAC04DatedE0OvsTj",
    "_$s10Foundation11JSONDecoderC25assumesTopLevelDictionarySbvgTj",
    "_$s10Foundation11JSONDecoderC25assumesTopLevelDictionarySbvsTj",
    "_$s10Foundation11JSONDecoderC34NonConformingFloatDecodingStrategyOMa",
    "_$s10Foundation11JSONDecoderC34NonConformingFloatDecodingStrategyOMn",
    "_$s10Foundation11JSONDecoderC34nonConformingFloatDecodingStrategyAC03NondefG0OvgTj",
    "_$s10Foundation11JSONDecoderC34nonConformingFloatDecodingStrategyAC03NondefG0OvsTj",
    "_$s10Foundation11JSONDecoderC6decode_4fromxxm_AA4DataVtKSeRzlFTj",
    "_$s10Foundation11JSONDecoderC8userInfoSDys010CodingUserD3KeyVypGvgTj",
    "_$s10Foundation11JSONDecoderC8userInfoSDys010CodingUserD3KeyVypGvsTj",
    "_$s10Foundation11JSONDecoderCACycfc",
    "_$s10Foundation11JSONDecoderCMa",
    "_$s10Foundation11JSONDecoderCMn",
    "_$s10Foundation11JSONEncoderC16OutputFormattingVMa",
    "_$s10Foundation11JSONEncoderC16OutputFormattingVMn",
    "_$s10Foundation11JSONEncoderC16outputFormattingAC06OutputD0VvgTj",
    "_$s10Foundation11JSONEncoderC16outputFormattingAC06OutputD0VvsTj",
    "_$s10Foundation11JSONEncoderC19KeyEncodingStrategyOMa",
    "_$s10Foundation11JSONEncoderC19KeyEncodingStrategyOMn",
    "_$s10Foundation11JSONEncoderC19keyEncodingStrategyAC03KeydE0OvgTj",
    "_$s10Foundation11JSONEncoderC19keyEncodingStrategyAC03KeydE0OvsTj",
    "_$s10Foundation11JSONEncoderC20DataEncodingStrategyOMa",
    "_$s10Foundation11JSONEncoderC20DataEncodingStrategyOMn",
    "_$s10Foundation11JSONEncoderC20DateEncodingStrategyO7iso8601yA2EmFWC",
    "_$s10Foundation11JSONEncoderC20DateEncodingStrategyOMa",
    "_$s10Foundation11JSONEncoderC20DateEncodingStrategyOMn",
    "_$s10Foundation11JSONEncoderC20dataEncodingStrategyAC04DatadE0OvgTj",
    "_$s10Foundation11JSONEncoderC20dataEncodingStrategyAC04DatadE0OvsTj",
    "_$s10Foundation11JSONEncoderC20dateEncodingStrategyAC04DatedE0OvgTj",
    "_$s10Foundation11JSONEncoderC20dateEncodingStrategyAC04DatedE0OvsTj",
    "_$s10Foundation11JSONEncoderC34NonConformingFloatEncodingStrategyOMa",
    "_$s10Foundation11JSONEncoderC34NonConformingFloatEncodingStrategyOMn",
    "_$s10Foundation11JSONEncoderC34nonConformingFloatEncodingStrategyAC03NondefG0OvgTj",
    "_$s10Foundation11JSONEncoderC34nonConformingFloatEncodingStrategyAC03NondefG0OvsTj",
    "_$s10Foundation11JSONEncoderC6encodeyAA4DataVxKSERzlFTj",
    "_$s10Foundation11JSONEncoderC8userInfoSDys010CodingUserD3KeyVypGvgTj",
    "_$s10Foundation11JSONEncoderC8userInfoSDys010CodingUserD3KeyVypGvsTj",
    "_$s10Foundation11JSONEncoderCACycfc",
    "_$s10Foundation11JSONEncoderCMa",
    "_$s10Foundation11JSONEncoderCMn",
    "_$s10Foundation12CharacterSetV10isSuperset2ofSbAC_tF",
    "_$s10Foundation12CharacterSetV11whitespacesACvgZ",
    "_$s10Foundation12CharacterSetV12charactersInACSSh_tcfC",
    "_$s10Foundation12CharacterSetV12intersectionyA2CF",
    "_$s10Foundation12CharacterSetV13alphanumericsACvgZ",
    "_$s10Foundation12CharacterSetV13decimalDigitsACvgZ",
    "_$s10Foundation12CharacterSetV14urlHostAllowedACvgZ",
    "_$s10Foundation12CharacterSetV14urlPathAllowedACvgZ",
    "_$s10Foundation12CharacterSetV14urlUserAllowedACvgZ",
    "_$s10Foundation12CharacterSetV15urlQueryAllowedACvgZ",
    "_$s10Foundation12CharacterSetV16lowercaseLettersACvgZ",
    "_$s10Foundation12CharacterSetV18capitalizedLettersACvgZ",
    "_$s10Foundation12CharacterSetV18urlFragmentAllowedACvgZ",
    "_$s10Foundation12CharacterSetV18urlPasswordAllowedACvgZ",
    "_$s10Foundation12CharacterSetV22whitespacesAndNewlinesACvgZ",
    "_$s10Foundation12CharacterSetV36_unconditionallyBridgeFromObjectiveCyACSo011NSCharacterC0CSgFZ",
    "_$s10Foundation12CharacterSetV5unionyA2CF",
    "_$s10Foundation12CharacterSetV6insert12charactersInySS_tF",
    "_$s10Foundation12CharacterSetV6insertySb8inserted_s7UnicodeO6ScalarV17memberAfterInserttAIF",
    "_$s10Foundation12CharacterSetV6remove12charactersInySS_tF",
    "_$s10Foundation12CharacterSetV8invertedACvg",
    "_$s10Foundation12CharacterSetV8newlinesACvgZ",
    "_$s10Foundation12CharacterSetVMa",
    "_$s10Foundation12CharacterSetVMn",
    "_$s10Foundation12CharacterSetVSQAAMc",
    "_$s10Foundation12CharacterSetVs0C7AlgebraAAMc",
    "_$s10Foundation12DataProtocolP7RegionsAC_7ElementSTAA15ContiguousBytesTn",
    "_$s10Foundation12DataProtocolP7RegionsAC_SKTn",
    "_$s10Foundation12DataProtocolP7regions7RegionsQzvgTj",
    "_$s10Foundation12DataProtocolPAAE10firstRange2of2inSny5IndexQzGSgqd___qd_0_tAaBRd__SXRd_0_5BoundQyd_0_AHRSr0_lF",
    "_$s10Foundation12DataProtocolPAAE9copyBytes2to4fromSiSryqd__G_qd_0_tSXRd_0_5BoundQyd_0_5IndexRtzr0_lF",
    "_$s10Foundation12DataProtocolPAAE9copyBytes2to4fromSiSw_qd__tSXRd__5BoundQyd__5IndexRtzlF",
    "_$s10Foundation12DataProtocolPAAE9copyBytes2to5countSiSryqd__G_SitlF",
    "_$s10Foundation12DataProtocolPAAE9copyBytes2to5countSiSw_SitF",
    "_$s10Foundation12DataProtocolPAAE9lastRange2of2inSny5IndexQzGSgqd___qd_0_tAaBRd__SXRd_0_5BoundQyd_0_AHRSr0_lF",
    "_$s10Foundation12DataProtocolTL",
    "_$s10Foundation12NotificationV19_bridgeToObjectiveCSo14NSNotificationCyF",
    "_$s10Foundation12NotificationV36_unconditionallyBridgeFromObjectiveCyACSo14NSNotificationCSgFZ",
    "_$s10Foundation12NotificationV4name6object8userInfoACSo18NSNotificationNamea_ypSgSDys11AnyHashableVypGSgtcfC",
    "_$s10Foundation12NotificationVMa",
    "_$s10Foundation12URLQueryItemV4nameSSvg",
    "_$s10Foundation12URLQueryItemV5valueSSSgvg",
    "_$s10Foundation12URLQueryItemVMa",
    "_$s10Foundation13URLComponentsV10queryItemsSayAA12URLQueryItemVGSgvg",
    "_$s10Foundation13URLComponentsV11encodedHostSSSgvs",
    "_$s10Foundation13URLComponentsV11rangeOfPathSnySS5IndexVGSgvg",
    "_$s10Foundation13URLComponentsV18percentEncodedHostSSSgvg",
    "_$s10Foundation13URLComponentsV18percentEncodedHostSSSgvs",
    "_$s10Foundation13URLComponentsV18percentEncodedPathSSvg",
    "_$s10Foundation13URLComponentsV18percentEncodedPathSSvs",
    "_$s10Foundation13URLComponentsV18percentEncodedUserSSSgvg",
    "_$s10Foundation13URLComponentsV18percentEncodedUserSSSgvs",
    "_$s10Foundation13URLComponentsV19percentEncodedQuerySSSgvg",
    "_$s10Foundation13URLComponentsV19percentEncodedQuerySSSgvs",
    "_$s10Foundation13URLComponentsV22percentEncodedFragmentSSSgvg",
    "_$s10Foundation13URLComponentsV22percentEncodedFragmentSSSgvs",
    "_$s10Foundation13URLComponentsV22percentEncodedPasswordSSSgvg",
    "_$s10Foundation13URLComponentsV22percentEncodedPasswordSSSgvs",
    "_$s10Foundation13URLComponentsV3url23resolvingAgainstBaseURLACSgAA0G0Vh_SbtcfC",
    "_$s10Foundation13URLComponentsV3urlAA3URLVSgvg",
    "_$s10Foundation13URLComponentsV4hostSSSgvg",
    "_$s10Foundation13URLComponentsV4hostSSSgvs",
    "_$s10Foundation13URLComponentsV4pathSSvs",
    "_$s10Foundation13URLComponentsV4portSiSgvg",
    "_$s10Foundation13URLComponentsV4portSiSgvs",
    "_$s10Foundation13URLComponentsV6schemeSSSgvg",
    "_$s10Foundation13URLComponentsV6schemeSSSgvs",
    "_$s10Foundation13URLComponentsV6stringSSSgvg",
    "_$s10Foundation13URLComponentsV8fragmentSSSgvs",
    "_$s10Foundation13URLComponentsVACycfC",
    "_$s10Foundation13URLComponentsVMa",
    "_$s10Foundation13URLComponentsVMn",
    "_$s10Foundation13URLComponentsVSHAAMc",
    "_$s10Foundation13URLComponentsVSQAAMc",
    "_$s10Foundation13__DataStorageC5bytes6length4copy11deallocator6offsetACSvSg_SiSbySv_SitcSgSitcfc",
    "_$s10Foundation13__DataStorageC5bytes6lengthACSVSg_Sitcfc",
    "_$s10Foundation13__DataStorageC6_bytesSvSgvg",
    "_$s10Foundation13__DataStorageC6lengthACSi_tcfc",
    "_$s10Foundation13__DataStorageC7_lengthSivg",
    "_$s10Foundation13__DataStorageC7_offsetSivg",
    "_$s10Foundation13__DataStorageC9_capacitySivM",
    "_$s10Foundation13__DataStorageCMa",
    "_$s10Foundation14DateComponentsV3daySiSgvg",
    "_$s10Foundation14DateComponentsV4dateAA0B0VSgvg",
    "_$s10Foundation14DateComponentsV4hourSiSgvg",
    "_$s10Foundation14DateComponentsV4yearSiSgvg",
    "_$s10Foundation14DateComponentsV5monthSiSgvg",
    "_$s10Foundation14DateComponentsV6minuteSiSgvg",
    "_$s10Foundation14DateComponentsV6secondSiSgvg",
    "_$s10Foundation14DateComponentsV8calendar8timeZone3era4year5month3day4hour6minute6second10nanosecond7weekday0O7Ordinal7quarter11weekOfMonth0rS4Year0h7ForWeeksU0AcA8CalendarVSg_AA04TimeF0VSgSiSgA13ZtcfC",
    "_$s10Foundation14DateComponentsVMa",
    "_$s10Foundation14LocalizedErrorPAAE10helpAnchorSSSgvg",
    "_$s10Foundation14LocalizedErrorPAAE13failureReasonSSSgvg",
    "_$s10Foundation14LocalizedErrorPAAE18recoverySuggestionSSSgvg",
    "_$s10Foundation15ContiguousBytesMp",
    "_$s10Foundation15ContiguousBytesP010withUnsafeC0yqd__qd__SWKXEKlFTj",
    "_$s10Foundation17NSLocalizedString_9tableName6bundle5value7commentS2S_SSSgSo8NSBundleCS2StF",
    "_$s10Foundation17URLResourceValuesV11isDirectorySbSgvg",
    "_$s10Foundation17URLResourceValuesV16isUbiquitousItemSbSgvg",
    "_$s10Foundation17URLResourceValuesV17contentAccessDateAA0F0VSgvg",
    "_$s10Foundation17URLResourceValuesV22totalFileAllocatedSizeSiSgvg",
    "_$s10Foundation17URLResourceValuesV8fileSizeSiSgvg",
    "_$s10Foundation17URLResourceValuesVMa",
    "_$s10Foundation17URLResourceValuesVMn",
    "_$s10Foundation19MutableDataProtocolPAAE10resetBytes2inyqd___tSXRd__5BoundQyd__5IndexRtzlF",
    "_$s10Foundation19PropertyListDecoderC6decode_4fromxxm_AA4DataVtKSeRzlFTj",
    "_$s10Foundation19PropertyListDecoderCACycfc",
    "_$s10Foundation19PropertyListDecoderCMa",
    "_$s10Foundation21_BridgedStoredNSErrorPAAE_8userInfox4CodeQz_SDySSypGtcfC",
    "_$s10Foundation22_convertErrorToNSErrorySo0E0Cs0C0_pF",
    "_$s10Foundation22_convertNSErrorToErrorys0E0_pSo0C0CSgF",
    "_$s10Foundation3URLV04baseB0ACSgvg",
    "_$s10Foundation3URLV06isFileB0Sbvg",
    "_$s10Foundation3URLV08absoluteB0ACvg",
    "_$s10Foundation3URLV12relativePathSSvg",
    "_$s10Foundation3URLV13pathExtensionSSvg",
    "_$s10Foundation3URLV14absoluteStringSSvg",
    "_$s10Foundation3URLV14resourceValues7forKeysAA011URLResourceD0VShySo16NSURLResourceKeyaG_tKF",
    "_$s10Foundation3URLV15fileURLWithPathACSSh_tcfC",
    "_$s10Foundation3URLV16hasDirectoryPathSbvg",
    "_$s10Foundation3URLV17lastPathComponentSSvg",
    "_$s10Foundation3URLV18documentsDirectoryACvgZ",
    "_$s10Foundation3URLV19_bridgeToObjectiveCSo5NSURLCyF",
    "_$s10Foundation3URLV21deletingPathExtensionACyF",
    "_$s10Foundation3URLV22appendingPathComponent_11isDirectoryACSS_SbtF",
    "_$s10Foundation3URLV22appendingPathComponentyACSSF",
    "_$s10Foundation3URLV22appendingPathExtensionyACSSF",
    "_$s10Foundation3URLV25deletingLastPathComponentACyF",
    "_$s10Foundation3URLV2eeoiySbAC_ACtFZ",
    "_$s10Foundation3URLV36_unconditionallyBridgeFromObjectiveCyACSo5NSURLCSgFZ",
    "_$s10Foundation3URLV36startAccessingSecurityScopedResourceSbyF",
    "_$s10Foundation3URLV4hostSSSgvg",
    "_$s10Foundation3URLV4path14percentEncodedSSSb_tF",
    "_$s10Foundation3URLV4pathSSvg",
    "_$s10Foundation3URLV4portSiSgvg",
    "_$s10Foundation3URLV5querySSSgvg",
    "_$s10Foundation3URLV6schemeSSSgvg",
    "_$s10Foundation3URLV6string10relativeToACSgSSh_AFhtcfC",
    "_$s10Foundation3URLV6stringACSgSSh_tcfC",
    "_$s10Foundation3URLVMa",
    "_$s10Foundation3URLVMn",
    "_$s10Foundation3URLVSEAAMc",
    "_$s10Foundation3URLVSHAAMc",
    "_$s10Foundation3URLVSQAAMc",
    "_$s10Foundation3URLVSeAAMc",
    "_$s10Foundation3URLVs23CustomStringConvertibleAAMc",
    "_$s10Foundation4DataV10LargeSliceV21ensureUniqueReferenceyyF",
    "_$s10Foundation4DataV10contentsOf7optionsAcA3URLVh_So20NSDataReadingOptionsVtKcfC",
    "_$s10Foundation4DataV11DeallocatorO12_deallocatoryySv_Sitcvg",
    "_$s10Foundation4DataV11DeallocatorO4noneyA2EmFWC",
    "_$s10Foundation4DataV11DeallocatorO6customyAEySv_SitccAEmFWC",
    "_$s10Foundation4DataV11DeallocatorOMa",
    "_$s10Foundation4DataV11InlineSliceV21ensureUniqueReferenceyyF",
    "_$s10Foundation4DataV13_copyContents12initializingAC8IteratorV_SitSrys5UInt8VG_tF",
    "_$s10Foundation4DataV13base64Encoded7optionsACSgSSh_So27NSDataBase64DecodingOptionsVtcfC",
    "_$s10Foundation4DataV14RangeReferenceCMa",
    "_$s10Foundation4DataV15_RepresentationO10resetBytes2inySnySiG_tF",
    "_$s10Foundation4DataV15_RepresentationO15replaceSubrange_4with5countySnySiG_SVSgSitF",
    "_$s10Foundation4DataV15_RepresentationO15reserveCapacityyySiF",
    "_$s10Foundation4DataV15_RepresentationO6append10contentsOfySW_tF",
    "_$s10Foundation4DataV15_RepresentationON",
    "_$s10Foundation4DataV15_RepresentationOyACSnySiGcig",
    "_$s10Foundation4DataV15_RepresentationOys5UInt8VSicig",
    "_$s10Foundation4DataV19_bridgeToObjectiveCSo6NSDataCyF",
    "_$s10Foundation4DataV19base64EncodedString7optionsSSSo27NSDataBase64EncodingOptionsV_tF",
    "_$s10Foundation4DataV36_unconditionallyBridgeFromObjectiveCyACSo6NSDataCSgFZ",
    "_$s10Foundation4DataV5range2of7options2inSnySiGSgAC_So19NSDataSearchOptionsVAItF",
    "_$s10Foundation4DataV5write2to7optionsyAA3URLV_So20NSDataWritingOptionsVtKF",
    "_$s10Foundation4DataV6appendyyACF",
    "_$s10Foundation4DataV7subdata2inACSnySiG_tF",
    "_$s10Foundation4DataV8IteratorV4nexts5UInt8VSgyF",
    "_$s10Foundation4DataV8IteratorVMa",
    "_$s10Foundation4DataV8IteratorVStAAMc",
    "_$s10Foundation4DataV8IteratorV_2atAeC_SitcfC",
    "_$s10Foundation4DataVAA0B8ProtocolAAMc",
    "_$s10Foundation4DataVMn",
    "_$s10Foundation4DataVN",
    "_$s10Foundation4DataVSEAAMc",
    "_$s10Foundation4DataVSeAAMc",
    "_$s10Foundation4DateV11FormatStyleV04TimeD0V7omittedAGvgZ",
    "_$s10Foundation4DateV11FormatStyleV04TimeD0VMa",
    "_$s10Foundation4DateV11FormatStyleV0bD0V11abbreviatedAGvgZ",
    "_$s10Foundation4DateV11FormatStyleV0bD0VMa",
    "_$s10Foundation4DateV11distantPastACvgZ",
    "_$s10Foundation4DateV12timeInterval5sinceACSd_ACtcfC",
    "_$s10Foundation4DateV17timeIntervalSinceySdACF",
    "_$s10Foundation4DateV18addingTimeIntervalyACSdF",
    "_$s10Foundation4DateV19RelativeFormatStyleV05UnitsE0V4wideAGvgZ",
    "_$s10Foundation4DateV19RelativeFormatStyleV05UnitsE0VMa",
    "_$s10Foundation4DateV19RelativeFormatStyleV12PresentationV5namedAGvgZ",
    "_$s10Foundation4DateV19RelativeFormatStyleV12PresentationVMa",
    "_$s10Foundation4DateV19RelativeFormatStyleVAA0dE0AAMc",
    "_$s10Foundation4DateV19RelativeFormatStyleVMa",
    "_$s10Foundation4DateV19_bridgeToObjectiveCSo6NSDateCyF",
    "_$s10Foundation4DateV1goiySbAC_ACtFZ",
    "_$s10Foundation4DateV1loiySbAC_ACtFZ",
    "_$s10Foundation4DateV1poiyA2C_SdtFZ",
    "_$s10Foundation4DateV20timeIntervalSinceNowACSd_tcfC",
    "_$s10Foundation4DateV20timeIntervalSinceNowSdvg",
    "_$s10Foundation4DateV21timeIntervalSince1970ACSd_tcfC",
    "_$s10Foundation4DateV21timeIntervalSince1970Sdvg",
    "_$s10Foundation4DateV2eeoiySbAC_ACtFZ",
    "_$s10Foundation4DateV36_unconditionallyBridgeFromObjectiveCyACSo6NSDateCSgFZ",
    "_$s10Foundation4DateV3nowACvgZ",
    "_$s10Foundation4DateV9formatted4date4timeSSAC11FormatStyleV0bG0V_AH04TimeG0VtF",
    "_$s10Foundation4DateV9formattedSSyF",
    "_$s10Foundation4DateV9formattedy12FormatOutputQzxAA0D5StyleRzAC0D5InputRtzlF",
    "_$s10Foundation4DateVACycfC",
    "_$s10Foundation4DateVMa",
    "_$s10Foundation4DateVMn",
    "_$s10Foundation4DateVSEAAMc",
    "_$s10Foundation4DateVSHAAMc",
    "_$s10Foundation4DateVSQAAMc",
    "_$s10Foundation4DateVSeAAMc",
    "_$s10Foundation4UUIDV10uuidStringACSgSSh_tcfC",
    "_$s10Foundation4UUIDV10uuidStringSSvg",
    "_$s10Foundation4UUIDV2eeoiySbAC_ACtFZ",
    "_$s10Foundation4UUIDV4uuidACs5UInt8V_A15Ft_tcfC",
    "_$s10Foundation4UUIDV4uuids5UInt8V_A15Ftvg",
    "_$s10Foundation4UUIDVACycfC",
    "_$s10Foundation4UUIDVMa",
    "_$s10Foundation4UUIDVMn",
    "_$s10Foundation4UUIDVSEAAMc",
    "_$s10Foundation4UUIDVSHAAMc",
    "_$s10Foundation4UUIDVSQAAMc",
    "_$s10Foundation4UUIDVSeAAMc",
    "_$s10Foundation4UUIDVs23CustomStringConvertibleAAMc",
    "_$s10Foundation6LocaleV10identifierACSS_tcfC",
    "_$s10Foundation6LocaleV19_bridgeToObjectiveCSo8NSLocaleCyF",
    "_$s10Foundation6LocaleVMa",
    "_$s10Foundation6LocaleVMn",
    "_$s10Foundation8CalendarV10IdentifierO7iso8601yA2EmFWC",
    "_$s10Foundation8CalendarV10IdentifierO9gregorianyA2EmFWC",
    "_$s10Foundation8CalendarV10IdentifierOMa",
    "_$s10Foundation8CalendarV10identifierA2C10IdentifierOh_tcfC",
    "_$s10Foundation8CalendarV10startOfDay3forAA4DateVAG_tF",
    "_$s10Foundation8CalendarV14dateComponents_4fromAA04DateD0VShyAC9ComponentOG_AA0F0VtF",
    "_$s10Foundation8CalendarV19_bridgeToObjectiveCSo10NSCalendarCyF",
    "_$s10Foundation8CalendarV7currentACvgZ",
    "_$s10Foundation8CalendarV9ComponentO3dayyA2EmFWC",
    "_$s10Foundation8CalendarV9ComponentO4houryA2EmFWC",
    "_$s10Foundation8CalendarV9ComponentO4yearyA2EmFWC",
    "_$s10Foundation8CalendarV9ComponentO5monthyA2EmFWC",
    "_$s10Foundation8CalendarV9ComponentO6minuteyA2EmFWC",
    "_$s10Foundation8CalendarV9ComponentO6secondyA2EmFWC",
    "_$s10Foundation8CalendarV9ComponentOMa",
    "_$s10Foundation8CalendarV9ComponentOMn",
    "_$s10Foundation8CalendarV9ComponentOSHAAMc",
    "_$s10Foundation8CalendarV9ComponentOSQAAMc",
    "_$s10Foundation8CalendarV9component_4fromSiAC9ComponentO_AA4DateVtF",
    "_$s10Foundation8CalendarVMa",
    "_$s10Foundation8CalendarVMn",
    "_$s10Foundation8TimeZoneV12abbreviationACSgSSh_tcfC",
    "_$s10Foundation8TimeZoneV14secondsFromGMTACSgSi_tcfC",
    "_$s10Foundation8TimeZoneV19_bridgeToObjectiveCSo06NSTimeC0CyF",
    "_$s10Foundation8TimeZoneV7currentACvgZ",
    "_$s10Foundation8TimeZoneVMa",
    "_$s10Foundation8TimeZoneVMn",
    "_$s10Foundation8URLErrorV4CodeV6badURLAEvgZ",
    "_$s10Foundation8URLErrorV4CodeV7unknownAEvgZ",
    "_$s10Foundation8URLErrorV4CodeVMa",
    "_$s10Foundation8URLErrorV8_nsErrorSo7NSErrorCvg",
    "_$s10Foundation8URLErrorVAA21_BridgedStoredNSErrorAAMc",
    "_$s10Foundation8URLErrorVMa",
    "_$s10Foundation9IndexPathV19_bridgeToObjectiveCSo07NSIndexC0CyF",
    "_$s10Foundation9IndexPathV36_unconditionallyBridgeFromObjectiveCyACSo07NSIndexC0CSgFZ",
    "_$s10Foundation9IndexPathVMa",
    "_$s12CoreGraphics7CGFloatV10FoundationE19_bridgeToObjectiveCSo8NSNumberCyF",
    "_$s10Foundation4DataV16CoreTransferable0D0ADMc",
    "_$s12CoreGraphics7CGFloatVMn",
    "_$s12CoreGraphics7CGFloatVN",
    "_$s12CoreGraphics7CGFloatVSQAAMc",
    "_$s14CoreFoundation9_CFObjectPAAE2eeoiySbx_xtFZ",
    "_$s14CoreFoundation9_CFObjectPAAE4hash4intoys6HasherVz_tF",
    "_$s14CoreFoundation9_CFObjectPAAE9hashValueSivg",
    "_$s6Darwin10TIOCGWINSZSuvg",
    "_$s6Darwin14POSIXErrorCodeOMn",
    "_$s6Darwin4openys5Int32VSPys4Int8VG_ADs6UInt16VtF",
    "_$s6Darwin4openys5Int32VSPys4Int8VG_ADtF",
    "_$s6Darwin5errnos5Int32Vvg",
    "_$s6Darwin5errnos5Int32Vvs",
    "_$s6Darwin5fcntlys5Int32VAD_A2DtF",
    "_$s6Darwin5ioctlys5Int32VAD_SuSvtF",
    "_$s6Darwin5noErrs5Int32Vvg",
    "_$s6Darwin6S_IFMTs6UInt16Vvg",
    "_$s6Darwin6openatys5Int32VAD_SPys4Int8VGADs6UInt16VtF",
    "_$s6Darwin6openatys5Int32VAD_SPys4Int8VGADtF",
    "_$s6Darwin6stderrSpySo7__sFILEVGvg",
    "_$s6Darwin6stdoutSpySo7__sFILEVGvg",
    "_$s6Darwin7SIG_IGNyys5Int32VXCvg",
    "_$s6Darwin7S_IFBLKs6UInt16Vvg",
    "_$s6Darwin7S_IFCHRs6UInt16Vvg",
    "_$s6Darwin7S_IFDIRs6UInt16Vvg",
    "_$s6Darwin7S_IFIFOs6UInt16Vvg",
    "_$s6Darwin7S_IFLNKs6UInt16Vvg",
    "_$s6Darwin7S_IFREGs6UInt16Vvg",
    "_$s6Darwin7S_IFWHTs6UInt16Vvg",
    "_$s6Darwin7S_IRGRPs6UInt16Vvg",
    "_$s6Darwin7S_IROTHs6UInt16Vvg",
    "_$s6Darwin7S_IRUSRs6UInt16Vvg",
    "_$s6Darwin7S_IWUSRs6UInt16Vvg",
    "_$s6Darwin8S_IFSOCKs6UInt16Vvg",
    "_$s10ObjectiveC8SelectorVyACSScfC",
    "_$s22UniformTypeIdentifiers6UTTypeV15xmlPropertyListACvgZ",
    "_$s22UniformTypeIdentifiers6UTTypeV17filenameExtension12conformingToACSgSS_ACtcfC",
    "_$s22UniformTypeIdentifiers6UTTypeV4dataACvgZ",
    "_$s22UniformTypeIdentifiers6UTTypeV5imageACvgZ",
    "_$s22UniformTypeIdentifiers6UTTypeVMa",
    "_$s22UniformTypeIdentifiers6UTTypeVMn",
    "_$s2os0A4_log_3dso0B0__ySo0a1_B7_type_ta_SVSo03OS_a1_B0Cs12StaticStringVs7CVarArg_pdtF",
    "_$s2os0A9_signpost_3dso3log4name0B2ID__ySo0a1_B7_type_ta_SVSo03OS_a1_D0Cs12StaticStringVAA010OSSignpostF0VALs7CVarArg_pdtF",
    "_$s2os0A9_signpost_3dso3log4name0B2IDySo0a1_B7_type_ta_SVSo03OS_a1_D0Cs12StaticStringVAA010OSSignpostF0VtF",
    "_$s2os12OSSignpostIDV3log6objectACSo03OS_a1_D0C_yXltcfC",
    "_$s2os12OSSignpostIDV3logACSo03OS_a1_D0C_tcfC",
    "_$s2os12OSSignpostIDVMa",
    "_$s2os6LoggerV9logObjectSo03OS_a1_C0Cvg",
    "_$s2os6LoggerV9subsystem8categoryACSS_SStcfC",
    "_$s2os6LoggerVMa",
    "_$s12CoreGraphics14CGPathFillRuleO7windingyA2CmFWC",
    "_$s12CoreGraphics14CGPathFillRuleOMa",
    "_$s10Foundation9IndexPathV5UIKitE3rowSivg",
    "_$s10Foundation9IndexPathV5UIKitE7sectionSivg",
    "_$s10Foundation14LocalizedErrorMp",
    "_$s10Foundation14LocalizedErrorPs0C0Tb",
    "_$s10Foundation14LocalizedErrorP16errorDescriptionSSSgvgTq",
    "_$s10Foundation14LocalizedErrorP13failureReasonSSSgvgTq",
    "_$s10Foundation14LocalizedErrorP18recoverySuggestionSSSgvgTq",
    "_$s10Foundation14LocalizedErrorP10helpAnchorSSSgvgTq",
    "_$s10Foundation3URLV14absoluteStringSSvpMV",
    "_$s10Foundation15ContiguousBytesP010withUnsafeC0yqd__qd__SWKXEKlFTq",
    "_$s10Foundation12DataProtocolMp",
    "_$s10Foundation12DataProtocolPSkTb",
    "_$s10Foundation12DataProtocolP11SubSequenceSl_AaBTn",
    "_$s10Foundation12DataProtocolP7RegionsAC_7ElementSTAaBTn",
    "_$s10Foundation12DataProtocolP7RegionsAC_7ElementST11SubSequenceSlAA15ContiguousBytesTn",
    "_$s10Foundation12DataProtocolP7regions7RegionsQzvgTq",
    "_$s10Foundation12DataProtocolP10firstRange2of2inSny5IndexQzGSgqd___qd_0_tAaBRd__SXRd_0_5BoundQyd_0_AHRSr0_lFTq",
    "_$s10Foundation12DataProtocolP9lastRange2of2inSny5IndexQzGSgqd___qd_0_tAaBRd__SXRd_0_5BoundQyd_0_AHRSr0_lFTq",
    "_$s10Foundation12DataProtocolP9copyBytes2to5countSiSw_SitFTq",
    "_$s10Foundation12DataProtocolP9copyBytes2to5countSiSryqd__G_SitlFTq",
    "_$s10Foundation12DataProtocolP9copyBytes2to4fromSiSw_qd__tSXRd__5BoundQyd__5IndexRtzlFTq",
    "_$s10Foundation12DataProtocolP9copyBytes2to4fromSiSryqd__G_qd_0_tSXRd_0_5BoundQyd_0_5IndexRtzr0_lFTq",
    "_$s10Foundation19MutableDataProtocolMp",
    "_$s10Foundation19MutableDataProtocolPAA0cD0Tb",
    "_$s10Foundation19MutableDataProtocolPSMTb",
    "_$s10Foundation19MutableDataProtocolPSmTb",
    "_$s10Foundation19MutableDataProtocolP10resetBytes2inyqd___tSXRd__5BoundQyd__5IndexRtzlFTq",
    "_$s14CoreFoundation9_CFObjectMp",
    "_$s14CoreFoundation9_CFObjectPSHTb",
    "_$s7Regions10Foundation12DataProtocolPTl",
    "_$s7Failure7Combine9PublisherPTl",
    "_$s11SubSequenceSlTl",
    "_$s18IntegerLiteralTypes013ExpressibleByaB0PTl",
    "_$s5IndexSlTl",
    "_$s5WordsSzTl",
    "_$s6StrideSxTl",
    "_$s7ElementSTTl",
    "_$s7IndicesSlTl",
    "_$s8AllCasess12CaseIterablePTl",
    "_$s8Elementss20LazySequenceProtocolPTl",
    "_$s8IteratorSTTl",
    "_$s8RawValueSYTl",
    "_$s9MagnitudeSjTl",
    "_$s13AsyncIteratorSciTl",
    "_$s7ElementScITl",
    "_$s7ElementSciTl",
    "_$s7Instants5ClockPTl",
    "_$s25ObjectWillChangePublisher7Combine010ObservableA0PTl",
    "_$s2IDs12IdentifiablePTl",
    "_$s15_ObjectiveCTypes01_A11CBridgeablePTl",
    "_$s4Body7SwiftUI4ViewPTl",
    "_$s14AnimatableData7SwiftUI0A0PTl",
    "_$s4Body7SwiftUI12ViewModifierPTl",
    "_$s10UIViewType7SwiftUI0A13RepresentablePTl",
    "_$s11Coordinator7SwiftUI19UIViewRepresentablePTl",
    "_$s4Body7SwiftUI3AppPTl",
    "_$s20UIViewControllerType7SwiftUI0aB13RepresentablePTl",
    "_$s11Coordinator7SwiftUI29UIViewControllerRepresentablePTl",
    "_$s4Body7SwiftUI14ToolbarContentPTl",
    "_$s7Elements10SetAlgebraPTl",
    "_$s19ArrayLiteralElements013ExpressibleByaB0PTl",
    "_$s7FailureScITl",
    "_$s7FailureSciTl",
    "_$s3Keys30KeyedEncodingContainerProtocolPTl",
    "_$s17StringLiteralTypes013ExpressibleByaB0PTl",
    "_$s34ExtendedGraphemeClusterLiteralTypes013ExpressibleByabcD0PTl",
    "_$s24UnicodeScalarLiteralTypes013ExpressibleByabC0PTl",
    "_$s3Keys30ExpressibleByDictionaryLiteralPTl",
    "_$s5Values30ExpressibleByDictionaryLiteralPTl",
    "_$s3Keys30KeyedDecodingContainerProtocolPTl",
    "_$s19StringInterpolations013ExpressibleByaB0PTl",
    "_$s7ElementStTl",
    "_$s17StringLiteralTypes0A21InterpolationProtocolPTl",
    "_$s6Output7Combine9PublisherPTl",
)

# SideStore 0.7.0-alpha missing, this lane only: Foundation 179 +
# UIKit 94 + AppIntents 97 + UniformTypeIdentifiers 11 + Intents 4 +
# WidgetKit 3 = 388 (module = first mangled component). Extension
# symbols (e.g. _$sSS10FoundationE...) belong to other lanes.
# One name is 257 chars: the loader trace buffer (256) truncates it
# to 255 in report.json, so the embedded entry is the full
# import name; truncated 255-char report names are skipped
# on input below rather than bound as bogus symbols.
SIDESTORE_LANE_SYMBOLS = (
    "_$s10Foundation23LocalizedStringResourceV13stringLiteralACSS_tcfC",
    "_$s10Foundation23LocalizedStringResourceV19stringInterpolationACSSAAE17LocalizationValueV0cF0V_tcfC",
    "_$s10Foundation23LocalizedStringResourceVMa",
    "_$s10Foundation23LocalizedStringResourceVMn",
    "_$s10AppIntents020CustomIntentMigratedaD0PAAE20persistentIdentifierSSvgZ",
    "_$s10AppIntents0A14ShortcutPhraseV19StringInterpolationV06appendF0yyAA0acD5TokenOF",
    "_$s10AppIntents0A14ShortcutPhraseV19StringInterpolationV13appendLiteralyySSF",
    "_$s10AppIntents0A14ShortcutPhraseV19StringInterpolationV15literalCapacity18interpolationCountAEyx_GSi_SitcfC",
    "_$s10AppIntents0A14ShortcutPhraseV19StringInterpolationVMn",
    "_$s10AppIntents0A14ShortcutPhraseV19stringInterpolationACyxGAC06StringF0Vyx_G_tcfC",
    "_$s10AppIntents0A14ShortcutPhraseVMn",
    "_$s10AppIntents0A16ShortcutsBuilderO10buildBlockySayAA0A8ShortcutVGAFd_tFZ",
    "_$s10AppIntents0A16ShortcutsBuilderO15buildExpressionyAA0A8ShortcutVAFFZ",
    "_$s10AppIntents0A19ShortcutPhraseTokenO15applicationNameyA2CmFWC",
    "_$s10AppIntents0A19ShortcutPhraseTokenOMa",
    "_$s10AppIntents0A6IntentPAAE04openA7WhenRunSbvgZ",
    "_$s10AppIntents0A6IntentPAAE11descriptionAA0C11DescriptionVSgvgZ",
    "_$s10AppIntents0A6IntentPAAE14isDiscoverableSbvgZ",
    "_$s10AppIntents0A6IntentPAAE14supportedModesAA0cE0VvgZ",
    "_$s10AppIntents0A6IntentPAAE16parameterSummaryQrvgZ",
    "_$s10AppIntents0A6IntentPAAE16parameterSummaryQrvpZQOMQ",
    "_$s10AppIntents0A6IntentPAAE20authenticationPolicyAA0c14AuthenticationE0OvgZ",
    "_$s10AppIntents0A6IntentPAAE20persistentIdentifierSSvgZ",
    "_$s10AppIntents0A8ShortcutV6intent7phrases10shortTitle15systemImageNameACx_SayAA0aC6PhraseVyxGG10Foundation23LocalizedStringResourceVSSYttcAA0A6IntentRzlufC",
    "_$s10AppIntents0A8ShortcutVMa",
    "_$s10AppIntents0A8ShortcutVMn",
    "_$s10AppIntents10IntentFileV4data10Foundation4DataVvg",
    "_$s10AppIntents10IntentFileVMa",
    "_$s10AppIntents10IntentFileVMn",
    "_$s10AppIntents12IntentDialogV13stringLiteralACSS_tcfC",
    "_$s10AppIntents12IntentDialogVMa",
    "_$s10AppIntents12IntentDialogVMn",
    "_$s10AppIntents12IntentResultPAAE6result6dialogAA0cD9ContainerVys5NeverOA2iA0C6DialogVGAK_tALRszrlFZ",
    "_$s10AppIntents12IntentResultPAAE6resultAA0cD9ContainerVys5NeverOA3HGyAIRszrlFZ",
    "_$s10AppIntents15IntentParameterC12wrappedValuexvg",
    "_$s10AppIntents15IntentParameterC14projectedValueACyxGvg",
    "_$s10AppIntents15IntentParameterCA2A0C4FileV9ValueTypeRtzrlE5title11description7default09supportedG11Identifiers07requestF6Dialog23inputConnectionBehaviorACyxG10Foundation23LocalizedStringResourceV_AQSg09UnwrappedG0QzSgYtSaySSGYtAA0cN0VSgAA05InputpQ0OYttcfC",
    "_$s10AppIntents15IntentParameterCMn",
    "_$s10AppIntents16IntentPredictionV21displayRepresentationACyxytGAA07DisplayF0Vyc_tcytRs_rlufC",
    "_$s10AppIntents16IntentPredictionVMn",
    "_$s10AppIntents16IntentPredictionVyxq_GAA0cD13ConfigurationAAMc",
    "_$s10AppIntents17ShortcutTileColorO4tealyA2CmFWC",
    "_$s10AppIntents17ShortcutTileColorOMa",
    "_$s10AppIntents21DisplayRepresentationV5ImageVMa",
    "_$s10AppIntents21DisplayRepresentationV5ImageVMn",
    "_$s10AppIntents21DisplayRepresentationV5title8subtitle5imageAC10Foundation23LocalizedStringResourceV_AISgAC5ImageVSgtcfC",
    "_$s10AppIntents21IntentResultContainerVMn",
    "_$s10AppIntents21IntentResultContainerVyxq_q0_q1_GAA0cD0AAMc",
    "_$s10AppIntents21IntentResultContainerVyxq_q0_q1_GAA14ProvidesDialogA2A0cG0VRs1_rlMc",
    "_$s10AppIntents22IntentParameterSummaryVMn",
    "_$s10AppIntents22IntentParameterSummaryV_5tableACyxGAA0dE6StringVyxG_SSSgtcfC",
    "_$s10AppIntents22IntentParameterSummaryVyxGAA0dE0AAMc",
    "_$s10AppIntents22ParameterSummaryStringV0E13InterpolationV06appendF0yyqd_0_AA12_IntentValueRd__s8SendableRd__s7KeyPathCyxAA0hC0Cyqd__GGRbd_0_r0_lF",
    "_$s10AppIntents22ParameterSummaryStringV0E13InterpolationV13appendLiteralyySSF",
    "_$s10AppIntents22ParameterSummaryStringV0E13InterpolationV15literalCapacity18interpolationCountAEyx_GSi_SitcfC",
    "_$s10AppIntents22ParameterSummaryStringV0E13InterpolationVMn",
    "_$s10AppIntents22ParameterSummaryStringV13stringLiteralACyxGSS_tcfC",
    "_$s10AppIntents22ParameterSummaryStringV19stringInterpolationACyxGAC0eG0Vyx_G_tcfC",
    "_$s10AppIntents22ParameterSummaryStringVMn",
    "_$s10AppIntents23InputConnectionBehaviorO7defaultyA2CmFWC",
    "_$s10AppIntents23InputConnectionBehaviorOMa",
    "_$s10AppIntents23ProgressReportingIntentPAAE8progressSo10NSProgressCvg",
    "_$s10AppIntents24IntentPredictionsBuilderO10buildBlockyqd__qd__0C0Qyd__RszAA0C23PredictionConfigurationRd__lFZ",
    "_$s10AppIntents24IntentPredictionsBuilderO15buildExpressionyqd__qd__0C0Qyd__RszAA0C23PredictionConfigurationRd__lFZ",
    "_$s10AppIntents27ForegroundContinuableIntentPAAE019requestToContinueInC0_12continuationqd__AA0E6DialogVSg_qd__yYaKScMYcXEtYaKs8SendableRd__lF",
    "_$s10AppIntents27ForegroundContinuableIntentPAAE019requestToContinueInC0_12continuationqd__AA0E6DialogVSg_qd__yYaKScMYcXEtYaKs8SendableRd__lFTu",
    "_$s9WidgetKit0A6CenterC18reloadAllTimelinesyyFTj",
    "_$s9WidgetKit0A6CenterC6sharedACvgZ",
    "_$s9WidgetKit0A6CenterCMa",
    "_$s7Intents10INShortcutO19_bridgeToObjectiveCSoABCyF",
    "_$s7Intents10INShortcutO6intentACSgSo8INIntentC_tcfC",
    "_$s7Intents10INShortcutOMa",
    "_$s7Intents10INShortcutOMn",
    "_$s22UniformTypeIdentifiers10UTTagClassV17filenameExtensionACvgZ",
    "_$s22UniformTypeIdentifiers10UTTagClassVMa",
    "_$s22UniformTypeIdentifiers6UTTypeV10identifierSSvg",
    "_$s22UniformTypeIdentifiers6UTTypeV10isDeclaredSbvg",
    "_$s22UniformTypeIdentifiers6UTTypeV3xmlACvgZ",
    "_$s22UniformTypeIdentifiers6UTTypeV4jsonACvgZ",
    "_$s22UniformTypeIdentifiers6UTTypeV4textACvgZ",
    "_$s22UniformTypeIdentifiers6UTTypeV5types3tag0F5Class12conformingToSayACGSS_AA05UTTagG0VACSgtFZ",
    "_$s22UniformTypeIdentifiers6UTTypeV6folderACvgZ",
    "_$s22UniformTypeIdentifiers6UTTypeV9plainTextACvgZ",
    "_$s22UniformTypeIdentifiers6UTTypeVyACSgSScfC",
    "_$s10Foundation10CocoaErrorV03_nsC0So7NSErrorCvg",
    "_$s10Foundation10CocoaErrorV4CodeV14fileNoSuchFileAEvgZ",
    "_$s10Foundation10CocoaErrorV4CodeV16fileReadTooLargeAEvgZ",
    "_$s10Foundation10CocoaErrorV4CodeV18fileReadNoSuchFileAEvgZ",
    "_$s10Foundation10CocoaErrorV4CodeV19fileWriteFileExistsAEvgZ",
    "_$s10Foundation10CocoaErrorV4CodeV20fileReadNoPermissionAEvgZ",
    "_$s10Foundation10CocoaErrorV4CodeV23fileReadInvalidFileNameAEvgZ",
    "_$s10Foundation10CocoaErrorV4CodeVSYAAMc",
    "_$s10Foundation10CocoaErrorVAA21_BridgedStoredNSErrorAAMc",
    "_$s10Foundation10CocoaErrorVMa",
    "_$s10Foundation10NSNotFoundSivg",
    "_$s10Foundation10POSIXErrorV8_nsErrorSo7NSErrorCvg",
    "_$s10Foundation10POSIXErrorVAA21_BridgedStoredNSErrorAAMc",
    "_$s10Foundation10POSIXErrorVMa",
    "_$s10Foundation10URLRequestV10httpMethodSSSgvg",
    "_$s10Foundation10URLRequestV10httpMethodSSSgvs",
    "_$s10Foundation10URLRequestV11cachePolicySo017NSURLRequestCacheD0Vvs",
    "_$s10Foundation10URLRequestV15timeoutIntervalSdvg",
    "_$s10Foundation10URLRequestV15timeoutIntervalSdvs",
    "_$s10Foundation10URLRequestV5value18forHTTPHeaderFieldSSSgSS_tF",
    "_$s10Foundation10URLRequestV8httpBodyAA4DataVSgvg",
    "_$s10Foundation10URLRequestV8httpBodyAA4DataVSgvs",
    "_$s10Foundation10URLRequestV8setValue_18forHTTPHeaderFieldySSSg_SStF",
    "_$s10Foundation11FormatStylePA2A09ByteCountbC0VRszrlE04byteE05style12allowedUnits13spellsOutZero014includesActualdE0A2E0C0O_AE0I0VS2btFZ",
    "_$s10Foundation11FormatStylePA2A4DateV07ISO8601bC0VRszrlE7iso8601AGvgZ",
    "_$s10Foundation11JSONDecoderC20DateDecodingStrategyO6customyAeA0C0Vs7Decoder_pKccAEmFWC",
    "_$s10Foundation11JSONDecoderC8userInfoSDys010CodingUserD3KeyVypGvMTj",
    "_$s10Foundation11JSONEncoderC16OutputFormattingV10sortedKeysAEvgZ",
    "_$s10Foundation11JSONEncoderC16OutputFormattingV13prettyPrintedAEvgZ",
    "_$s10Foundation11JSONEncoderC16OutputFormattingV22withoutEscapingSlashesAEvgZ",
    "_$s10Foundation11JSONEncoderC16OutputFormattingVs10SetAlgebraAAMc",
    "_$s10Foundation11JSONEncoderC8userInfoSDys010CodingUserD3KeyVypGvMTj",
    "_$s10Foundation12CharacterSetV19_bridgeToObjectiveCSo011NSCharacterC0CyF",
    "_$s10Foundation12CharacterSetV8containsySbs7UnicodeO6ScalarVF",
    "_$s10Foundation12DataProtocolPA2A15ContiguousBytesRzrlE04copyE02to4fromySryqd__G_qd_0_tSXRd_0_5BoundQyd_0_5IndexSlRtzr0_lF",
    "_$s10Foundation12NotificationV4nameSo18NSNotificationNameavg",
    "_$s10Foundation12NotificationV6objectypSgvg",
    "_$s10Foundation12NotificationV8userInfoSDys11AnyHashableVypGSgvg",
    "_$s10Foundation12NotificationVMn",
    "_$s10Foundation12URLQueryItemV4name5valueACSSh_SSSghtcfC",
    "_$s10Foundation12URLQueryItemVMn",
    "_$s10Foundation13CustomNSErrorP9errorCodeSivgTj",
    "_$s10Foundation13CustomNSErrorPAAE11errorDomainSSvgZ",
    "_$s10Foundation13CustomNSErrorPAAE13errorUserInfoSDySSypGvg",
    "_$s10Foundation13CustomNSErrorPAAE9errorCodeSivg",
    "_$s10Foundation13ParseStrategyPA2A4DateV18ISO8601FormatStyleVRszrlE7iso8601AGvgZ",
    "_$s10Foundation13URLComponentsV10queryItemsSayAA12URLQueryItemVGSgvs",
    "_$s10Foundation13URLComponentsV4pathSSvg",
    "_$s10Foundation13URLComponentsV5querySSSgvg",
    "_$s10Foundation13URLComponentsV6stringACSgSSh_tcfC",
    "_$s10Foundation13__DataStorageC27ensureUniqueBufferReference9growingTo5clearySi_SbtF",
    "_$s10Foundation13__DataStorageC8capacityACSi_tcfc",
    "_$s10Foundation14DateComponentsV10nanosecondSiSgvg",
    "_$s10Foundation14DateComponentsV19_bridgeToObjectiveCSo06NSDateC0CyF",
    "_$s10Foundation14LocalizedErrorP13failureReasonSSSgvgTj",
    "_$s10Foundation14LocalizedErrorP16errorDescriptionSSSgvgTj",
    "_$s10Foundation16AttributedStringV10charactersAC13CharacterViewVvg",
    "_$s10Foundation16AttributedStringV13CharacterViewVMa",
    "_$s10Foundation16AttributedStringV13CharacterViewVSTAAMc",
    "_$s10Foundation16AttributedStringV17FormattingOptionsVMa",
    "_$s10Foundation16AttributedStringV17FormattingOptionsVMn",
    "_$s10Foundation16AttributedStringV17FormattingOptionsVs10SetAlgebraAAMc",
    "_$s10Foundation16AttributedStringV9localized7options5table6bundle6locale7commentACSSAAE17LocalizationValueV_AC17FormattingOptionsVSSSgSo8NSBundleCSgAA6LocaleVSgs06StaticC0VSgtcfC",
    "_$s10Foundation16AttributedStringVMa",
    "_$s10Foundation17URLResourceValuesV13isRegularFileSbSgvg",
    "_$s10Foundation17URLResourceValuesV17contentAccessDateAA0F0VSgvs",
    "_$s10Foundation17URLResourceValuesV19volumeTotalCapacitySiSgvg",
    "_$s10Foundation17URLResourceValuesV23contentModificationDateAA0F0VSgvg",
    "_$s10Foundation17URLResourceValuesV23volumeAvailableCapacitySiSgvg",
    "_$s10Foundation17URLResourceValuesV40volumeAvailableCapacityForImportantUsages5Int64VSgvg",
    "_$s10Foundation17URLResourceValuesV4nameSSSgvg",
    "_$s10Foundation17URLResourceValuesVACycfC",
    "_$s10Foundation18AttributeContainerVMa",
    "_$s10Foundation18AttributeContainerVy5ValueQzSgxmcAA19AttributedStringKeyRzluis",
    "_$s10Foundation20ByteCountFormatStyleV0E0O4fileyA2EmFWC",
    "_$s10Foundation20ByteCountFormatStyleV0E0OMa",
    "_$s10Foundation20ByteCountFormatStyleV5UnitsV3allAEvgZ",
    "_$s10Foundation20ByteCountFormatStyleV5UnitsVMa",
    "_$s10Foundation20ByteCountFormatStyleVAA0dE0AAMc",
    "_$s10Foundation20ByteCountFormatStyleVMa",
    "_$s10Foundation20PersonNameComponentsV05givenC0SSSgvs",
    "_$s10Foundation20PersonNameComponentsV06familyC0SSSgvs",
    "_$s10Foundation20PersonNameComponentsV19_bridgeToObjectiveCSo08NSPersoncD0CyF",
    "_$s10Foundation20PersonNameComponentsVACycfC",
    "_$s10Foundation20PersonNameComponentsVMa",
    "_$s10Foundation21NSKeyValueObservationCMn",
    "_$s10Foundation21_BridgedStoredNSErrorPAAE4code4CodeQzvg",
    "_$s10Foundation24NSKeyValueObservedChangeV03newC0xSgvg",
    "_$s10Foundation24NSKeyValueObservedChangeV03oldC0xSgvg",
    "_$s10Foundation24NSKeyValueObservedChangeVMn",
    "_$s10Foundation25NSFastEnumerationIteratorV4nextypSgyF",
    "_$s10Foundation25NSFastEnumerationIteratorVMa",
    "_$s10Foundation25NSFastEnumerationIteratorVStAAMc",
    "_$s10Foundation27_KeyValueCodingAndObservingPAAE7observe_7options13changeHandlerAA05NSKeyC11ObservationCs0B4PathCyxqd__G_So0kcF7OptionsVyx_AA0kC14ObservedChangeVyqd__GtctlF",
    "_$s10Foundation3URLV016standardizedFileB0ACvg",
    "_$s10Foundation3URLV12standardizedACvg",
    "_$s10Foundation3URLV14pathComponentsSaySSGvg",
    "_$s10Foundation3URLV15fileURLWithPath10relativeToACSSh_ACSghtcfC",
    "_$s10Foundation3URLV15fileURLWithPath11isDirectoryACSSh_SbtcfC",
    "_$s10Foundation3URLV17setResourceValuesyyAA011URLResourceE0VKF",
    "_$s10Foundation3URLV23resolvingSymlinksInPathACyF",
    "_$s10Foundation3URLV24checkResourceIsReachableSbyKF",
    "_$s10Foundation3URLV35stopAccessingSecurityScopedResourceyyF",
    "_$s10Foundation4DataV10LargeSliceV6append10contentsOfySW_tF",
    "_$s10Foundation4DataV11DeallocatorO4freeyA2EmFWC",
    "_$s10Foundation4DataV11InlineSliceV6append10contentsOfySW_tF",
    "_$s10Foundation4DataV15_RepresentationO22withUnsafeMutableBytesyxxSwKXEKlF",
    "_$s10Foundation4DataV15_RepresentationO5countAESi_tcfC",
    "_$s10Foundation4DataV15_RepresentationOyAESWcfC",
    "_$s10Foundation4DataV15_RepresentationOys5UInt8VSicis",
    "_$s10Foundation4DataV15withUnsafeBytesyxxSWKXEKlF",
    "_$s10Foundation4DataV4hash4intoys6HasherVz_tF",
    "_$s10Foundation4DataV5countSivg",
    "_$s10Foundation4DataV6append10contentsOfySays5UInt8VG_tF",
    "_$s10Foundation4DataV6append10contentsOfyx_tSTRzs5UInt8V7ElementRtzlF",
    "_$s10Foundation4DataV8advanced2byACSi_tF",
    "_$s10Foundation4DataVAA15ContiguousBytesAAWP",
    "_$s10Foundation4DataVSTAAMc",
    "_$s10Foundation4DataVSlAAMc",
    "_$s10Foundation4DataVSmAAMc",
    "_$s10Foundation4DateV026timeIntervalSinceReferenceB0ACSd_tcfC",
    "_$s10Foundation4DateV026timeIntervalSinceReferenceB0SdvgZ",
    "_$s10Foundation4DateV11descriptionSSvg",
    "_$s10Foundation4DateV18ISO8601FormatStyleVAA0dE0AAMc",
    "_$s10Foundation4DateV18ISO8601FormatStyleVAA13ParseStrategyAAMc",
    "_$s10Foundation4DateV18ISO8601FormatStyleVMa",
    "_$s10Foundation4DateVSLAAMc",
    "_$s10Foundation4DateV_8strategyAC10ParseInputQz_xtKcAA0D8StrategyRzAC0D6OutputRtzlufC",
    "_$s10Foundation4DateVs23CustomStringConvertibleAAMc",
    "_$s10Foundation5NSLogyySS_s7CVarArg_pdtF",
    "_$s10Foundation6LocaleV7currentACvgZ",
    "_$s10Foundation8CalendarV13isDateInTodayySbAA0D0VF",
    "_$s10Foundation8CalendarV14dateComponents_4from2toAA04DateD0VShyAC9ComponentOG_AA0G0VAMtF",
    "_$s10Foundation8CalendarV4date8byAdding5value2to18wrappingComponentsAA4DateVSgAC9ComponentO_SiAJSbtF",
    "_$s10Foundation8CalendarV9ComponentO10nanosecondyA2EmFWC",
    "_$s10Foundation8IndexSetV0B0VMa",
    "_$s10Foundation8IndexSetV0B0VSQAAMc",
    "_$s10Foundation8IndexSetV19_bridgeToObjectiveCSo07NSIndexC0CyF",
    "_$s10Foundation8IndexSetV5firstSiSgvg",
    "_$s10Foundation8IndexSetV7integerACSi_tcfC",
    "_$s10Foundation8IndexSetVMa",
    "_$s10Foundation8IndexSetVMn",
    "_$s10Foundation8IndexSetVSTAAMc",
    "_$s10Foundation8IndexSetVSlAAMc",
    "_$s10Foundation8IndexSetVs0C7AlgebraAAMc",
    "_$s10Foundation8TimeZoneV12abbreviation3forSSSgAA4DateV_tF",
    "_$s10Foundation8URLErrorV4CodeV14cannotFindHostAEvgZ",
    "_$s10Foundation8URLErrorV4CodeV16fileDoesNotExistAEvgZ",
    "_$s10Foundation8URLErrorV4CodeV23noPermissionsToReadFileAEvgZ",
    "_$s10Foundation8URLErrorV4CodeV8timedOutAEvgZ",
    "_$s10Foundation8URLErrorV4CodeVSYAAMc",
    "_$s10Foundation8URLErrorVMn",
    "_$s10Foundation9IndexPathV2eeoiySbAC_ACtFZ",
    "_$s10Foundation9IndexPathVMn",
    "_$s10Foundation9IndexPathVSHAAMc",
    "_$s10Foundation9IndexPathVSQAAMc",
    "_$s10Foundation9IndexPathVs23CustomStringConvertibleAAMc",
    "_$s10Foundation15AttributeScopesO5UIKitE0D10AttributesV015ForegroundColorB0OAA19AttributedStringKeyADMc",
    "_$s10Foundation15AttributeScopesO5UIKitE0D10AttributesV015ForegroundColorB0ON",
    "_$s10Foundation15AttributeScopesO5UIKitE0D10AttributesV04FontB0OAA19AttributedStringKeyADMc",
    "_$s10Foundation15AttributeScopesO5UIKitE0D10AttributesV04FontB0ON",
    "_$s10Foundation9IndexPathV5UIKitE3row7sectionACSi_SitcfC",
    "_$s10Foundation9IndexPathV5UIKitE4item7sectionACSi_SitcfC",
    "_$s10Foundation9IndexPathV5UIKitE4itemSivg",
    "_$s5UIKit15UICellAccessoryV10customView13configurationA2C06CustomE13ConfigurationV_tFZ",
    "_$s5UIKit15UICellAccessoryV13DeleteOptionsV8isHidden19reservedLayoutWidth9tintColor010backgroundL0AESbSg_AC0I9DimensionOSgSo7UIColorCSgAPtcfC",
    "_$s5UIKit15UICellAccessoryV13DeleteOptionsVMa",
    "_$s5UIKit15UICellAccessoryV13DetailOptionsV8isHidden19reservedLayoutWidth9tintColorAESbSg_AC0I9DimensionOSgSo7UIColorCSgtcfC",
    "_$s5UIKit15UICellAccessoryV13DetailOptionsVMa",
    "_$s5UIKit15UICellAccessoryV14DisplayedStateO11whenEditingyA2EmFWC",
    "_$s5UIKit15UICellAccessoryV14DisplayedStateO6alwaysyA2EmFWC",
    "_$s5UIKit15UICellAccessoryV14DisplayedStateOMa",
    "_$s5UIKit15UICellAccessoryV14DisplayedStateOMn",
    "_$s5UIKit15UICellAccessoryV15LayoutDimensionOMa",
    "_$s5UIKit15UICellAccessoryV15LayoutDimensionOMn",
    "_$s5UIKit15UICellAccessoryV16CheckmarkOptionsV8isHidden19reservedLayoutWidth9tintColorAESbSg_AC0I9DimensionOSgSo7UIColorCSgtcfC",
    "_$s5UIKit15UICellAccessoryV16CheckmarkOptionsVMa",
    "_$s5UIKit15UICellAccessoryV23CustomViewConfigurationV06customE09placement8isHidden19reservedLayoutWidth9tintColor18maintainsFixedSizeAESo6UIViewC_AC9PlacementOSbSgAC0L9DimensionOSgSo7UIColorCSgAPtcfC",
    "_$s5UIKit15UICellAccessoryV23CustomViewConfigurationVMa",
    "_$s5UIKit15UICellAccessoryV6delete9displayed7options13actionHandlerA2C14DisplayedStateO_AC13DeleteOptionsVyycSgtFZ",
    "_$s5UIKit15UICellAccessoryV6detail9displayed7options13actionHandlerA2C14DisplayedStateO_AC13DetailOptionsVyycSgtFZ",
    "_$s5UIKit15UICellAccessoryV9PlacementO8trailingyAeC14DisplayedStateO_SiSayACGctcAEmFWC",
    "_$s5UIKit15UICellAccessoryV9PlacementOMa",
    "_$s5UIKit15UICellAccessoryV9checkmark9displayed7optionsA2C14DisplayedStateO_AC16CheckmarkOptionsVtFZ",
    "_$s5UIKit15UICellAccessoryVMa",
    "_$s5UIKit15UICellAccessoryVMn",
    "_$s5UIKit24UICellConfigurationStateV13isHighlightedSbvg",
    "_$s5UIKit24UICellConfigurationStateV36_unconditionallyBridgeFromObjectiveCyACSoABCSgFZ",
    "_$s5UIKit24UICellConfigurationStateVAA015UIConfigurationD0AAWP",
    "_$s5UIKit24UICellConfigurationStateVMa",
    "_$s5UIKit25UIBackgroundConfigurationV12cornerRadius12CoreGraphics7CGFloatVvs",
    "_$s5UIKit25UIBackgroundConfigurationV12visualEffectSo08UIVisualE0CSgvs",
    "_$s5UIKit25UIBackgroundConfigurationV13listPlainCellACyFZ",
    "_$s5UIKit25UIBackgroundConfigurationV15backgroundColorSo7UIColorCSgvs",
    "_$s5UIKit25UIBackgroundConfigurationV15listGroupedCellACyFZ",
    "_$s5UIKit25UIBackgroundConfigurationV26backgroundColorTransformerAA015UIConfigurationeF0VSgvs",
    "_$s5UIKit25UIBackgroundConfigurationV5clearACyFZ",
    "_$s5UIKit25UIBackgroundConfigurationV5imageSo7UIImageCSgvg",
    "_$s5UIKit25UIBackgroundConfigurationVMa",
    "_$s5UIKit25UIBackgroundConfigurationVMn",
    "_$s5UIKit26UIListContentConfigurationV11plainHeaderACyFZ",
    "_$s5UIKit26UIListContentConfigurationV13groupedHeaderACyFZ",
    "_$s5UIKit26UIListContentConfigurationV13secondaryTextSSSgvs",
    "_$s5UIKit26UIListContentConfigurationV14TextPropertiesV0E9AlignmentO6centeryA2GmFWC",
    "_$s5UIKit26UIListContentConfigurationV14TextPropertiesV0E9AlignmentOMa",
    "_$s5UIKit26UIListContentConfigurationV14TextPropertiesV13numberOfLinesSivs",
    "_$s5UIKit26UIListContentConfigurationV14TextPropertiesV4fontSo6UIFontCvg",
    "_$s5UIKit26UIListContentConfigurationV14TextPropertiesV4fontSo6UIFontCvs",
    "_$s5UIKit26UIListContentConfigurationV14TextPropertiesV5colorSo7UIColorCvg",
    "_$s5UIKit26UIListContentConfigurationV14TextPropertiesV5colorSo7UIColorCvs",
    "_$s5UIKit26UIListContentConfigurationV14TextPropertiesV9alignmentAE0E9AlignmentOvs",
    "_$s5UIKit26UIListContentConfigurationV14TextPropertiesVMa",
    "_$s5UIKit26UIListContentConfigurationV14textPropertiesAC04TextF0VvM",
    "_$s5UIKit26UIListContentConfigurationV14textPropertiesAC04TextF0Vvg",
    "_$s5UIKit26UIListContentConfigurationV15ImagePropertiesV11maximumSizeSo6CGSizeVvs",
    "_$s5UIKit26UIListContentConfigurationV15ImagePropertiesV12cornerRadius12CoreGraphics7CGFloatVvs",
    "_$s5UIKit26UIListContentConfigurationV15ImagePropertiesV18reservedLayoutSizeSo6CGSizeVvs",
    "_$s5UIKit26UIListContentConfigurationV15ImagePropertiesV9tintColorSo7UIColorCSgvs",
    "_$s5UIKit26UIListContentConfigurationV15imagePropertiesAC05ImageF0VvM",
    "_$s5UIKit26UIListContentConfigurationV18imageToTextPadding12CoreGraphics7CGFloatVvs",
    "_$s5UIKit26UIListContentConfigurationV23secondaryTextPropertiesAC0fG0VvM",
    "_$s5UIKit26UIListContentConfigurationV24directionalLayoutMarginsSo23NSDirectionalEdgeInsetsVvM",
    "_$s5UIKit26UIListContentConfigurationV27prominentInsetGroupedHeaderACyFZ",
    "_$s5UIKit26UIListContentConfigurationV34textToSecondaryTextVerticalPadding12CoreGraphics7CGFloatVvs",
    "_$s5UIKit26UIListContentConfigurationV4cellACyFZ",
    "_$s5UIKit26UIListContentConfigurationV4textSSSgvg",
    "_$s5UIKit26UIListContentConfigurationV4textSSSgvs",
    "_$s5UIKit26UIListContentConfigurationV5imageSo7UIImageCSgvs",
    "_$s5UIKit26UIListContentConfigurationV7updated3forAcA20UIConfigurationState_p_tF",
    "_$s5UIKit26UIListContentConfigurationVAA09UIContentD0AAWP",
    "_$s5UIKit26UIListContentConfigurationVMa",
    "_$s5UIKit26UIListContentConfigurationVMn",
    "_$s5UIKit28UIListSeparatorConfigurationV06bottomC6InsetsSo017NSDirectionalEdgeF0VvM",
    "_$s5UIKit28UIListSeparatorConfigurationV5colorSo7UIColorCvs",
    "_$s5UIKit31UIConfigurationColorTransformerVMa",
    "_$s5UIKit31UIConfigurationColorTransformerVMn",
    "_$s5UIKit31UIConfigurationColorTransformerVyACSo7UIColorCAEccfC",
    "_$s5UIKit35UICollectionLayoutListConfigurationV020trailingSwipeActionsE8ProviderSo07UISwipehE0CSg10Foundation9IndexPathVcSgvs",
    "_$s5UIKit35UICollectionLayoutListConfigurationV09separatorE0AA015UIListSeparatorE0VvM",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10AppearanceO12insetGroupedyA2EmFWC",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10AppearanceO5plainyA2EmFWC",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10AppearanceO7groupedyA2EmFWC",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10AppearanceOMa",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10FooterModeO13supplementaryyA2EmFWC",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10FooterModeO4noneyA2EmFWC",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10FooterModeOMa",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10HeaderModeO13supplementaryyA2EmFWC",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10HeaderModeO4noneyA2EmFWC",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10HeaderModeOMa",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10appearanceA2C10AppearanceO_tcfC",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10footerModeAC06FooterG0Ovs",
    "_$s5UIKit35UICollectionLayoutListConfigurationV10headerModeAC06HeaderG0Ovs",
    "_$s5UIKit35UICollectionLayoutListConfigurationV15backgroundColorSo7UIColorCSgvs",
    "_$s5UIKit35UICollectionLayoutListConfigurationV15showsSeparatorsSbvs",
    "_$s5UIKit35UICollectionLayoutListConfigurationVMa",
    "_$s5UIKit40UIConfigurationTextAttributesTransformerVMa",
    "_$s5UIKit40UIConfigurationTextAttributesTransformerVMn",
    "_$s5UIKit40UIConfigurationTextAttributesTransformerVyAC10Foundation18AttributeContainerVAFccfC",
    "_$s10Foundation13CustomNSErrorMp",
    "_$s10Foundation13CustomNSErrorPs5ErrorTb",
    "_$s10Foundation13CustomNSErrorP11errorDomainSSvgZTq",
    "_$s10Foundation13CustomNSErrorP9errorCodeSivgTq",
    "_$s10Foundation13CustomNSErrorP13errorUserInfoSDySSypGvgTq",
    "_$s10Foundation3URLV4pathSSvpMV",
    "_$s10Foundation26_ObjectiveCBridgeableErrorMp",
    "_$s10Foundation26_ObjectiveCBridgeableErrorPs0D0Tb",
    "_$s10Foundation26_ObjectiveCBridgeableErrorP15_bridgedNSErrorxSgSo0F0Ch_tcfCTq",
    "_$s10AppIntents0A17ShortcutsProviderMp",
    "_$s10AppIntents0A17ShortcutsProviderP03appC0SayAA0A8ShortcutVGvgZTq",
    "_$s10AppIntents0A17ShortcutsProviderP17shortcutTileColorAA08ShortcutfG0OvgZTq",
    "_$s10AppIntents0A6IntentMp",
    "_$s10AppIntents0A6IntentPAA24PersistentlyIdentifiableTb",
    "_$s10AppIntents0A6IntentPAA09_SupportsA12DependenciesTb",
    "_$s10AppIntents0A6IntentP13PerformResultAC_AA0cE0Tn",
    "_$s10AppIntents0A6IntentP14SummaryContentAC_AA09ParameterD0Tn",
    "_$s10AppIntents0A6IntentP5title10Foundation23LocalizedStringResourceVvgZTq",
    "_$s10AppIntents0A6IntentP04openA7WhenRunSbvgZTq",
    "_$s10AppIntents0A6IntentP14supportedModesAA0cE0VvgZTq",
    "_$s10AppIntents0A6IntentP20authenticationPolicyAA0c14AuthenticationE0OvgZTq",
    "_$s10AppIntents0A6IntentP14isDiscoverableSbvgZTq",
    "_$s10AppIntents0A6IntentP16parameterSummary0E7ContentQzvgZTq",
    "_$s10AppIntents0A6IntentP11descriptionAA0C11DescriptionVSgvgZTq",
    "_$s10AppIntents0A6IntentP7perform13PerformResultQzyYaKFTq",
    "_$s10AppIntents0A6IntentPxycfCTq",
    "_$s10AppIntents23ProgressReportingIntentMp",
    "_$s10AppIntents23ProgressReportingIntentPAA0aE0Tb",
    "_$s10AppIntents24PersistentlyIdentifiableMp",
    "_$s10AppIntents24PersistentlyIdentifiableP20persistentIdentifierSSvgZTq",
    "_$s10AppIntents09_SupportsA12DependenciesMp",
    "_$s10AppIntents020CustomIntentMigratedaD0Mp",
    "_$s10AppIntents020CustomIntentMigratedaD0PAA0aD0Tb",
    "_$s10AppIntents020CustomIntentMigratedaD0P15intentClassNameSSvgZTq",
    "_$s10AppIntents17PredictableIntentMp",
    "_$s10AppIntents17PredictableIntentPAA0aD0Tb",
    "_$s10AppIntents17PredictableIntentP10PredictionAC_AA0dE13ConfigurationTn",
    "_$s10AppIntents17PredictableIntentP23predictionConfiguration10PredictionQzvgZTq",
    "_$s10AppIntents27ForegroundContinuableIntentMp",
    "_$s10AppIntents27ForegroundContinuableIntentPAA0aE0Tb",
    "_$s10AppIntents29IntentPredictionConfigurationMp",
    "_$s10AppIntents16ParameterSummaryMp",
    "_$s10AppIntents14ProvidesDialogMp",
    "_$s10AppIntents12IntentResultMp",
    "_$s10Foundation40CustomLocalizedStringResourceConvertibleMp",
    "_$s10Foundation40CustomLocalizedStringResourceConvertibleP09localizeddE0AA0cdE0VvgTq",
    # Last 7 SideStore missing after the 6-lane swarm merge
    # (1768 -> 7): Dispatch/ObjectiveC/os/AppIntents-associated.
    "_$s8Dispatch0A13TimeoutResultO2eeoiySbAC_ACtFZ",
    "_$s10ObjectiveC8ObjCBoolVMn",
    "_$s10ObjectiveC8SelectorVMn",
    "_$s2os0A4_log_3dso0B04type_ys12StaticStringV_SVSgSo03OS_a1_B0CSo0a1_b1_D2_tas7CVarArg_pdtF",
    "_$s13PerformResult10AppIntents0C6IntentPTl",
    "_$s14SummaryContent10AppIntents0C6IntentPTl",
    "_$s10Prediction10AppIntents17PredictableIntentPTl",
)



def classify(sym):
    """Return (category, kind-label). Category is the suffix or
    'Ma' / 'real' / 'real-double' / 'addressor' / 'stub'."""
    for suffix, _enum, label in DESCRIPTOR_KINDS:
        if sym.endswith(suffix):
            return suffix, label
    if sym.endswith("Ma"):
        return "Ma", "metadata accessor"
    if sym in REAL_BODIES:
        return "real", "public constant/default (real)"
    if sym in REAL_DOUBLE_BODIES:
        return "real-double", "Double getter (real)"
    if sym.endswith("vM"):
        # Mutable addressor: must return a writable pointer, never
        # NULL, or the guest dereferences it immediately.
        return "addressor", "mutable addressor (zeroed storage)"
    return "stub", "function (zero stub)"


def main(argv):
    repo = Path(__file__).resolve().parent.parent
    dst = Path(argv[2]) if len(argv) > 2 else repo / "src" / "swift_foundation.c"

    extra = []
    if len(argv) > 1 and argv[1] != "-":
        src = Path(argv[1])
        if src.suffix == ".json":
            report = json.loads(src.read_text())
            extra = [s for s in report.get("missing_names", [])
                     if module_of(s) in LANE_MODULES and len(s) != 255]
        else:
            extra = [ln.strip() for ln in src.read_text().splitlines()
                     if ln.strip()]
    # Union, embedded first: never unbind a previously bound symbol.
    syms = list(dict.fromkeys(
        list(BASELINE_SYMBOLS) + list(SIDESTORE_LANE_SYMBOLS) + extra))
    bad = [s for s in syms if not re.fullmatch(r"_\$s[A-Za-z0-9_]+", s)]
    if bad:
        sys.exit(f"error: unexpected symbol shape: {bad}")
    missing_real = [s for s in list(REAL_BODIES) + list(REAL_DOUBLE_BODIES)
                    if s not in syms]
    if missing_real:
        sys.exit(f"error: REAL_BODIES not in symbol list: {missing_real}")

    cats = [classify(s) for s in syms]
    counts = collections.Counter(c for c, _ in cats)

    out = []
    out.append(f"""\
/* GENERATED by scripts/gen-swift-foundation.py -- do not edit by hand.
   Regenerate: scripts/gen-swift-foundation.py [report.json|list|-]
   Clean-room Swift Foundation/UIKit/AppIntents/Intents/WidgetKit/
   UniformTypeIdentifiers (+ older CoreFoundation/Darwin/os) surface:
   {len(syms)} mangled symbols a guest imports, implemented by us from
   the public API/mangling surface only. No Apple code or bytes.
 *
 * HONEST LIMITS, by design:
 * - Descriptor symbols (Mp/Tl/Tb/Tn/Mn/Mf/Mc/TL/WP/Tq/Tu/N/vpMV/
 *   QOMQ) are static descriptor objects: distinct, non-NULL, writable
 *   identity tokens carrying their kind and mangled name. They are
 *   NOT Swift ABI descriptor layout (no relative-pointer fields,
 *   witness-table entries or field descriptors), so guest code that
 *   dereferences descriptor internals will not work; code that only
 *   needs the symbol to resolve and compare identity will.
 * - Metadata accessors (Ma) return ina_fake_metadata(name).
 * - Mutable addressors (vM) return per-symbol zeroed writable
 *   storage, so a guest writing through them does not fault; the
 *   storage is not shared with the matching getter/setter stubs, so
 *   values written there are not read back through them.
 * - Real: Darwin/POSIX constants, errno, stdout/stderr, NSNotFound,
 *   CocoaError.Code / URLError.Code raw values,
 *   JSONEncoder.OutputFormatting raw values, AppIntent Bool defaults
 *   (openAppWhenRun/isDiscoverable), and
 *   Date.timeIntervalSinceReferenceDate (wall clock, 1s resolution).
 * - Every other function is a stub returning a zeroed two-word
 *   result (0/NULL/false in both integer return registers), ignoring
 *   its arguments. That does not initialise indirect (sret) struct
 *   results, floating-point returns, or Swift error registers, and
 *   it performs no Foundation/UIKit/AppIntents behaviour (no JSON,
 *   URL, Data, bridging, intent execution, widget reload, ...). It
 *   exists so the loader can bind every import; semantics are later
 *   work. */
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <time.h>
#include "ina_internal.h"

enum InaSwiftDescriptorKind {{
    INA_SF_KIND_ACCESSOR = 1,""")
    for i, (suffix, enum, label) in enumerate(DESCRIPTOR_KINDS):
        out.append(f"    INA_SF_KIND_{enum} = {i + 2}, /* {suffix}: {label} */")
    out.append("""\
};

struct InaSwiftDescriptor {
    long kind;          /* enum InaSwiftDescriptorKind */
    const char *name;   /* mangled symbol name (diagnostics/identity) */
    long reserved[6];   /* zero; room for a future real layout */
};

/* Two-word zero result for stubs: covers one- and two-word integer
   returns (Int/Bool/pointer, String/Optional/struct pairs) on both
   AAPCS64 (x0,x1) and x86-64 SysV (rax,rdx). */
struct InaSfPair { long first; long second; };
""")

    # One descriptor object per descriptor symbol. (Ma accessors
    # return ina_fake_metadata(name), so they need no descriptor.)
    desc_id = {}   # symbol -> C identifier of its descriptor
    for i, (sym, (cat, label)) in enumerate(zip(syms, cats)):
        if cat in KIND_ENUM:
            desc_id[sym] = f"ina_sf_desc_{i}"
            out.append(
                f"static struct InaSwiftDescriptor ina_sf_desc_{i} = "
                f"{{ INA_SF_KIND_{KIND_ENUM[cat]}, \"{sym}\", {{0}} }};"
                f" /* {label} */")
    out.append("")

    # Per-symbol zeroed storage for mutable addressors (vM).
    for i, (sym, (cat, _)) in enumerate(zip(syms, cats)):
        if cat == "addressor":
            out.append(f"static long ina_sf_storage_{i}[8];"
                       f" /* addressor storage: {sym} */")
    out.append("")

    # Functions: accessors, real getters, addressors, zero stubs. Each gets
    # its own function so addresses stay distinct. Arguments are taken
    # as register-sized longs and ignored (except errno setter); extra
    # guest arguments in registers/stack are harmless under AAPCS64 and
    # x86-64 SysV for a callee that does not read them.
    fn_id = {}
    for i, (sym, (cat, label)) in enumerate(zip(syms, cats)):
        if cat in KIND_ENUM:
            continue
        fn_id[sym] = f"ina_sf_fn_{i}"
        if cat == "Ma":
            body = f'return ina_fake_metadata("{sym}");'  # VWT-bearing metadata, not descriptor token
            args = "long a0, long a1, long a2, long a3"
            out.append(f"static void *ina_sf_fn_{i}({args}) "
                       f"{{ (void)a0; (void)a1; (void)a2; (void)a3; {body} }}"
                       f" /* {label}: {sym} */")
        elif cat == "real":
            out.append(f"static long ina_sf_fn_{i}(long a0) "
                       f"{{ (void)a0; {REAL_BODIES[sym]} }}"
                       f" /* {label}: {sym} */")
        elif cat == "real-double":
            out.append(f"static double ina_sf_fn_{i}(long a0) "
                       f"{{ (void)a0; {REAL_DOUBLE_BODIES[sym]} }}"
                       f" /* {label}: {sym} */")
        elif cat == "addressor":
            out.append(f"static void *ina_sf_fn_{i}(long a0, long a1, long a2, long a3) "
                       f"{{ (void)a0; (void)a1; (void)a2; (void)a3; "
                       f"return ina_sf_storage_{i}; }}"
                       f" /* {label}: {sym} */")
        else:
            out.append(f"static struct InaSfPair ina_sf_fn_{i}(long a0, long a1, long a2, long a3) "
                       f"{{ (void)a0; (void)a1; (void)a2; (void)a3; "
                       f"struct InaSfPair r = {{0, 0}}; return r; }}"
                       f" /* {label}: {sym} */")
    out.append("")

    out.append("struct InaSym { const char *name; void *addr; };")
    out.append("const struct InaSym ina_swift_foundation_symbols[] = {")
    for i, (sym, (cat, label)) in enumerate(zip(syms, cats)):
        addr = (f"&{desc_id[sym]}" if cat in KIND_ENUM
                else fn_id[sym])
        out.append(f"    {{\"{sym}\", (void *){addr}}}, /* {i} {cat} */")
    out.append("    {NULL, NULL},")
    out.append("};")
    out.append("const int ina_swift_foundation_symbol_count =")
    out.append("    (int)(sizeof(ina_swift_foundation_symbols) /")
    out.append("          sizeof(ina_swift_foundation_symbols[0])) - 1;")
    out.append(f"_Static_assert(sizeof(ina_swift_foundation_symbols) /")
    out.append(f"               sizeof(ina_swift_foundation_symbols[0]) == {len(syms) + 1},")
    out.append(f"               \"expected {len(syms)} symbols + NULL sentinel\");")
    out.append("")

    dst.write_text("\n".join(out))
    total_desc = sum(counts[s] for s, _, _ in DESCRIPTOR_KINDS)
    print(f"wrote {dst}: {len(syms)} symbols")
    for suffix, _enum, label in DESCRIPTOR_KINDS:
        print(f"  descriptor {suffix:5s} {counts[suffix]:4d}  {label}")
    print(f"  descriptor total {total_desc}")
    print(f"  Ma accessor      {counts['Ma']:4d}")
    print(f"  real function    {counts['real'] + counts['real-double']:4d}")
    print(f"  addressor        {counts['addressor']:4d}")
    print(f"  stub function    {counts['stub']:4d}")
    assert (total_desc + counts["Ma"] + counts["real"]
            + counts["real-double"] + counts["addressor"]
            + counts["stub"] == len(syms))


if __name__ == "__main__":
    main(sys.argv)
