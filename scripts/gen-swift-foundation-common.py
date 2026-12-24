#!/usr/bin/env python3
"""Generate src/swift_foundation_common.c from the embedded catalog list.

Clean-room: input is only mangled symbol names imported by guests;
every implementation is ours, from the public Swift/Foundation API
and mangling surface. No Apple code, headers or bytes.

Provenance of CATALOG_COMMON_SYMBOLS (664): missing_names union of
/tmp/catalog-{local,util,emu,media}/*/report.json (17 distinct
bundle_ids; Delta counted once across its two reports), kept when
the same symbol was missing in >= 2 distinct apps AND it is general
Swift/Foundation surface -- Swift stdlib module (_$ss), stdlib-type
symbols (_$sS, excluding extensions/conformances owned by UIKit,
Dispatch, CloudKit, CoreGraphics, AppIntents, CoreMedia, StoreKit,
PhotosUI, SwiftUI, ObjectiveC, WidgetKit, Intents, Network, Combine,
CryptoKit, SwiftData, RealmSwift), Foundation (_$s10Foundation), or
the Swift runtime (_swift*) -- AND it was not already bound in any
src/*.c symbol table on main 2c14c40. App-specific symbols are
excluded by the >=2-apps + module filters. The number before each
name is its distinct-app count in that catalog.

Usage: scripts/gen-swift-foundation-common.py [OUTPUT]
Deterministic: embedded list only, no timestamps.
"""
import collections
import re
import sys
from pathlib import Path

# Descriptor suffixes are DATA in Swift, never functions (same
# convention as gen-swift-foundation.py / gen-swift-stdlib.py).
DESCRIPTOR_KINDS = [
    ("vpMV", "VPMV", "property descriptor"),
    ("QOMQ", "QOMQ", "opaque type descriptor"),
    ("Mp", "MP", "protocol descriptor"),
    ("Tl", "TL_ASSOC", "associated type descriptor"),
    ("Tb", "TB", "base conformance descriptor"),
    ("Tn", "TN", "associated conformance descriptor"),
    ("Mn", "MN", "nominal type descriptor"),
    ("Mf", "MF", "full type metadata"),
    ("ML", "ML", "metadata lazily initialized"),
    ("Mc", "MC", "protocol conformance descriptor"),
    ("TL", "TL_LAZY", "lazy protocol witness table cache"),
    ("WP", "WP", "protocol witness table"),
    ("Tq", "TQ", "method descriptor"),
    ("Tu", "TU", "async function pointer"),
    ("ON", "ON", "opaque type metadata"),
    ("VN", "VN", "value metadata"),
    ("Mo", "MO", "metadata for ObjC class"),
    ("WN", "WN", "witness table accessor data"),
    ("N", "N", "type metadata"),
]
KIND_ENUM = {suffix: enum for suffix, enum, _ in DESCRIPTOR_KINDS}

# Trivially real one-word getters: public raw values
# (NSCocoaErrorDomain / NSURLErrorDomain / NSStringEncoding).
REAL_BODIES = {
    # CocoaError.Code
    "_$s10Foundation10CocoaErrorV4CodeV15fileReadUnknownAEvgZ": "return 256;",
    "_$s10Foundation10CocoaErrorV4CodeV16fileWriteUnknownAEvgZ": "return 512;",
    "_$s10Foundation10CocoaErrorV4CodeV19fileReadCorruptFileAEvgZ": "return 259;",
    "_$s10Foundation10CocoaErrorV4CodeV13userCancelledAEvgZ": "return 3072;",
    "_$s10Foundation10CocoaErrorV19fileWriteFileExistsAC4CodeVvgZ": "return 516;",
    # URLError.Code
    "_$s10Foundation8URLErrorV4CodeV9cancelledAEvgZ": "return -999;",
    "_$s10Foundation8URLErrorV4CodeV19cannotConnectToHostAEvgZ": "return -1004;",
    "_$s10Foundation8URLErrorV4CodeV21networkConnectionLostAEvgZ": "return -1005;",
    "_$s10Foundation8URLErrorV4CodeV15dnsLookupFailedAEvgZ": "return -1006;",
    "_$s10Foundation8URLErrorV4CodeV19resourceUnavailableAEvgZ": "return -1008;",
    "_$s10Foundation8URLErrorV4CodeV22notConnectedToInternetAEvgZ": "return -1009;",
    "_$s10Foundation8URLErrorV4CodeV17badServerResponseAEvgZ": "return -1011;",
    "_$s10Foundation8URLErrorV4CodeV26userAuthenticationRequiredAEvgZ": "return -1013;",
    "_$s10Foundation8URLErrorV4CodeV14dataNotAllowedAEvgZ": "return -1020;",
    # String.Encoding (NSStringEncoding raw values)
    "_$sSS10FoundationE8EncodingV6symbolACvgZ": "return 6;",
    "_$sSS10FoundationE8EncodingV13nonLossyASCIIACvgZ": "return 7;",
    "_$sSS10FoundationE8EncodingV8shiftJISACvgZ": "return 8;",
    "_$sSS10FoundationE8EncodingV9isoLatin2ACvgZ": "return 9;",
    "_$sSS10FoundationE8EncodingV7unicodeACvgZ": "return 10;",
    "_$sSS10FoundationE8EncodingV13windowsCP1251ACvgZ": "return 11;",
    "_$sSS10FoundationE8EncodingV13windowsCP1252ACvgZ": "return 12;",
    "_$sSS10FoundationE8EncodingV13windowsCP1253ACvgZ": "return 13;",
    "_$sSS10FoundationE8EncodingV13windowsCP1254ACvgZ": "return 14;",
    "_$sSS10FoundationE8EncodingV13windowsCP1250ACvgZ": "return 15;",
    "_$sSS10FoundationE8EncodingV9iso2022JPACvgZ": "return 21;",
    "_$sSS10FoundationE8EncodingV10macOSRomanACvgZ": "return 30;",
    "_$sSS10FoundationE8EncodingV11japaneseEUCACvgZ": "return 3;",
    "_$sSS10FoundationE8EncodingV5utf16ACvgZ": "return 10; /* == unicode */",
    "_$sSS10FoundationE8EncodingV14utf16BigEndianACvgZ": "return 0x90000100L;",
    "_$sSS10FoundationE8EncodingV5utf32ACvgZ": "return 0x8c000100L;",
    "_$sSS10FoundationE8EncodingV14utf32BigEndianACvgZ": "return 0x98000100L;",
    "_$sSS10FoundationE8EncodingV17utf32LittleEndianACvgZ": "return 0x9c000100L;",
}

# Double getters whose value is the receiver word itself: Date is one
# Double (seconds since reference date) and Measurement.value is its
# first field, passed in the FP register.
REAL_DOUBLE_IDENTITY = {
    "_$s10Foundation4DateV026timeIntervalSinceReferenceB0Sdvg",
    "_$s10Foundation11MeasurementV5valueSdvg",
}

# _swift runtime entry points with a conservative real body in the
# template below (name -> C function). _swift_retain_xN/_release_xN
# are generated per-register helpers, not listed here.
RUNTIME_IMPLS = {
    "_swift_isUniquelyReferenced_nonNull": "ina_sfc_is_unique_nonnull",
    "_swift_runtimeSupportsNoncopyableTypes": "ina_sfc_return_false",
    "_swift_task_isCancelledWithFlags": "ina_sfc_return_false",
    "_swift_task_getMainExecutor": "ina_sfc_main_executor",
    "_swift_task_localValueGet": "ina_sfc_return_null",
    "_swift_task_localValuePush": "ina_sfc_noop",
    "_swift_task_localValuePop": "ina_sfc_noop",
    "_swift_task_deinitOnExecutor": "ina_sfc_noop",
    "_swift_setAtReferenceWritableKeyPath": "ina_sfc_noop",
    "_swift_deallocUninitializedObject": "ina_sfc_dealloc_uninitialized",
    "_swift_getObjCClassFromObject": "ina_sfc_objc_class_from_object",
    "_swift_dynamicCastMetatypeUnconditional": "ina_sfc_identity",
    "_swift_dynamicCastTypeToObjCProtocolConditional": "ina_sfc_return_null",
    "_swift_conformsToProtocol2": "ina_sfc_return_null",
    "_swift_getOpaqueTypeConformance2": "ina_sfc_return_null",
    "_swift_getOpaqueTypeMetadata2": "ina_sfc_metadata_pair",
    "_swift_getTypeByMangledNameInContext2": "ina_sfc_metadata_pair",
    "_swift_getTypeByMangledNameInContextInMetadataState2": "ina_sfc_metadata_pair",
    "_swift_getExtendedFunctionTypeMetadata": "ina_sfc_metadata_pair",
    "_swift_weakCopyInit": "ina_sfc_weak_copy",
    "_swift_weakCopyAssign": "ina_sfc_weak_copy",
    "_swift_weakTakeInit": "ina_sfc_weak_take",
    "_swift_weakTakeAssign": "ina_sfc_weak_take",
    "_swift_unknownObjectUnownedInit": "ina_sfc_unowned_init",
    "_swift_unknownObjectUnownedDestroy": "ina_sfc_unowned_destroy",
    "_swift_unknownObjectUnownedLoadStrong": "ina_sfc_unowned_load_strong",
}

CATALOG_COMMON_SYMBOLS = (
    (5, "_$s10Foundation10CocoaErrorV19fileWriteFileExistsAC4CodeVvgZ"),
    (3, "_$s10Foundation10CocoaErrorV4CodeV13userCancelledAEvgZ"),
    (2, "_$s10Foundation10CocoaErrorV4CodeV15fileReadUnknownAEvgZ"),
    (2, "_$s10Foundation10CocoaErrorV4CodeV16fileWriteUnknownAEvgZ"),
    (3, "_$s10Foundation10CocoaErrorV4CodeV19fileReadCorruptFileAEvgZ"),
    (5, "_$s10Foundation10CocoaErrorV4CodeVAA01_cD8ProtocolAAMc"),
    (2, "_$s10Foundation10CocoaErrorV4CodeVSQAAMc"),
    (2, "_$s10Foundation10CocoaErrorV5error_8userInfo3urls0C0_pAC4CodeV_SDys11AnyHashableVypGSgAA3URLVSgtFZ"),
    (2, "_$s10Foundation10CocoaErrorVs0C0AAMc"),
    (3, "_$s10Foundation10URLRequestV3urlAA3URLVSgvs"),
    (4, "_$s10Foundation10URLRequestV8addValue_18forHTTPHeaderFieldySS_SStF"),
    (2, "_$s10Foundation10URLRequestVSQAAMc"),
    (2, "_$s10Foundation11FormatStyleMp"),
    (2, "_$s10Foundation11FormatStylePAASo9NSDecimalaAAEABV8CurrencyVRszrlE8currency4codeAHSS_tFZ"),
    (5, "_$s10Foundation11JSONDecoderC19KeyDecodingStrategyO20convertFromSnakeCaseyA2EmFWC"),
    (2, "_$s10Foundation11JSONDecoderC20DateDecodingStrategyO010deferredToC0yA2EmFWC"),
    (3, "_$s10Foundation11JSONDecoderC20DateDecodingStrategyO16secondsSince1970yA2EmFWC"),
    (2, "_$s10Foundation11JSONDecoderC20DateDecodingStrategyO21millisecondsSince1970yA2EmFWC"),
    (2, "_$s10Foundation11JSONDecoderC20DateDecodingStrategyO9formattedyAESo15NSDateFormatterCcAEmFWC"),
    (4, "_$s10Foundation11JSONEncoderC19KeyEncodingStrategyO18convertToSnakeCaseyA2EmFWC"),
    (2, "_$s10Foundation11JSONEncoderC20DateEncodingStrategyO010deferredToC0yA2EmFWC"),
    (2, "_$s10Foundation11JSONEncoderC20DateEncodingStrategyO16secondsSince1970yA2EmFWC"),
    (3, "_$s10Foundation11JSONEncoderC20DateEncodingStrategyO6customyAEyAA0C0V_s7Encoder_ptKccAEmFWC"),
    (6, "_$s10Foundation11JSONEncoderC20DateEncodingStrategyO9formattedyAESo15NSDateFormatterCcAEmFWC"),
    (2, "_$s10Foundation11MeasurementV4unitxvg"),
    (4, "_$s10Foundation11MeasurementV5value4unitACyxGSd_xtcfC"),
    (4, "_$s10Foundation11MeasurementV5valueSdvg"),
    (3, "_$s10Foundation11MeasurementVAASo11NSDimensionCRbzrlE9converted2toACyxGx_tF"),
    (5, "_$s10Foundation11MeasurementVMn"),
    (4, "_$s10Foundation12CharacterSetV17controlCharactersACvgZ"),
    (2, "_$s10Foundation12CharacterSetV21punctuationCharactersACvgZ"),
    (3, "_$s10Foundation12CharacterSetV7lettersACvgZ"),
    (2, "_$s10Foundation12CharacterSetVSHAAMc"),
    (2, "_$s10Foundation12DateIntervalVMa"),
    (2, "_$s10Foundation13URLComponentsV24percentEncodedQueryItemsSayAA12URLQueryItemVGSgvg"),
    (2, "_$s10Foundation13URLComponentsV3url10relativeToAA3URLVSgAH_tF"),
    (3, "_$s10Foundation13URLComponentsV4pathSSvM"),
    (2, "_$s10Foundation13URLComponentsV4userSSSgvg"),
    (2, "_$s10Foundation13URLComponentsV4userSSSgvs"),
    (2, "_$s10Foundation13URLComponentsV5querySSSgvs"),
    (2, "_$s10Foundation13URLComponentsV8passwordSSSgvg"),
    (2, "_$s10Foundation13URLComponentsV8passwordSSSgvs"),
    (3, "_$s10Foundation13__DataStorageC12_deallocatorySv_SitcSgvg"),
    (2, "_$s10Foundation14DateComponentsV10weekOfYearSiSgvg"),
    (5, "_$s10Foundation14LocalizedErrorPAAE16errorDescriptionSSSgvg"),
    (2, "_$s10Foundation14SortDescriptorVMn"),
    (2, "_$s10Foundation14SortDescriptorV_10comparatorACyxGs7KeyPathCyxSSG_SSAAE18StandardComparatorVtcfC"),
    (2, "_$s10Foundation14SortDescriptorV_5orderACyxGs7KeyPathCyxqd__G_AA0B5OrderOtcSLRd__lufC"),
    (3, "_$s10Foundation15AttributeScopesO0A10AttributesV04LinkB0OAA19AttributedStringKeyAAMc"),
    (2, "_$s10Foundation15AttributeScopesO0A10AttributesV04LinkB0OMn"),
    (3, "_$s10Foundation15AttributeScopesO0A10AttributesV04LinkB0ON"),
    (2, "_$s10Foundation15AttributeScopesO0A10AttributesV4linkAE04LinkB0Ovg"),
    (2, "_$s10Foundation15AttributeScopesO0A10AttributesV4linkAE04LinkB0OvpMV"),
    (2, "_$s10Foundation15AttributeScopesO0A10AttributesVMn"),
    (2, "_$s10Foundation15AttributeScopesO5UIKitE0D10AttributesV04FontB0OMn"),
    (2, "_$s10Foundation15AttributeScopesO5UIKitE0D10AttributesV4fontAF04FontB0Ovg"),
    (2, "_$s10Foundation15AttributeScopesO5UIKitE0D10AttributesV4fontAF04FontB0OvpMV"),
    (2, "_$s10Foundation15AttributeScopesO5UIKitE0D10AttributesVAA0B5ScopeADMc"),
    (2, "_$s10Foundation15AttributeScopesO5UIKitE0D10AttributesVMa"),
    (3, "_$s10Foundation15AttributeScopesO5UIKitE0D10AttributesVMn"),
    (2, "_$s10Foundation15AttributeScopesO5UIKitE5uiKitAcDE0D10AttributesVmvg"),
    (2, "_$s10Foundation15AttributeScopesO5UIKitE5uiKitAcDE0D10AttributesVmvpMV"),
    (2, "_$s10Foundation15AttributeScopesO7SwiftUIE0D12UIAttributesV015ForegroundColorB0OAA19AttributedStringKeyADMc"),
    (2, "_$s10Foundation15AttributeScopesO7SwiftUIE0D12UIAttributesV015ForegroundColorB0ON"),
    (2, "_$s10Foundation15AttributeScopesOMn"),
    (3, "_$s10Foundation16AttributedStringV13stringLiteralACSS_tcfC"),
    (2, "_$s10Foundation16AttributedStringV15mergeAttributes_0D6PolicyyAA18AttributeContainerV_AC0g5MergeF0OtF"),
    (2, "_$s10Foundation16AttributedStringV20AttributeMergePolicyO11keepCurrentyA2EmFWC"),
    (2, "_$s10Foundation16AttributedStringV20AttributeMergePolicyO7keepNewyA2EmFWC"),
    (3, "_$s10Foundation16AttributedStringV20AttributeMergePolicyOMa"),
    (2, "_$s10Foundation16AttributedStringV22MarkdownParsingOptionsV13FailurePolicyO10throwErroryA2GmFWC"),
    (2, "_$s10Foundation16AttributedStringV22MarkdownParsingOptionsV13FailurePolicyOMa"),
    (2, "_$s10Foundation16AttributedStringV22MarkdownParsingOptionsV17InterpretedSyntaxO30inlineOnlyPreservingWhitespaceyA2GmFWC"),
    (2, "_$s10Foundation16AttributedStringV22MarkdownParsingOptionsV17InterpretedSyntaxO4fullyA2GmFWC"),
    (2, "_$s10Foundation16AttributedStringV22MarkdownParsingOptionsV17InterpretedSyntaxOMa"),
    (2, "_$s10Foundation16AttributedStringV22MarkdownParsingOptionsV24allowsExtendedAttributes17interpretedSyntax13failurePolicy12languageCodeAESb_AE011InterpretedK0OAE07FailureM0OSSSgtcfC"),
    (2, "_$s10Foundation16AttributedStringV22MarkdownParsingOptionsVMa"),
    (2, "_$s10Foundation16AttributedStringV2peoiyyACz_ACtFZ"),
    (2, "_$s10Foundation16AttributedStringV5IndexVMn"),
    (2, "_$s10Foundation16AttributedStringV8markdown7options7baseURLACSS_AC22MarkdownParsingOptionsVAA0G0VSgtKcfC"),
    (2, "_$s10Foundation16AttributedStringVAA0bC8ProtocolAAMc"),
    (5, "_$s10Foundation16AttributedStringVMn"),
    (5, "_$s10Foundation16AttributedStringV_10attributesACSS_AA18AttributeContainerVtcfC"),
    (2, "_$s10Foundation16AttributedStringVy5ValueQzSgxmcAA0bC3KeyRzluis"),
    (2, "_$s10Foundation16AttributedStringVyAA0B9SubstringVxcSXRzAC5IndexV5BoundRtzluiM"),
    (2, "_$s10Foundation16AttributedStringVyACSo012NSAttributedC0CcfC"),
    (2, "_$s10Foundation17KeyPathComparatorVMn"),
    (2, "_$s10Foundation17KeyPathComparatorV_5orderACyxGs0bC0Cyxqd__G_AA9SortOrderOtcSLRd__lufC"),
    (2, "_$s10Foundation17KeyPathComparatorVyxGAA04SortD0AAMc"),
    (3, "_$s10Foundation17URLResourceValuesV12creationDateAA0E0VSgvg"),
    (2, "_$s10Foundation17URLResourceValuesV20isExcludedFromBackupSbSgvs"),
    (2, "_$s10Foundation17URLResourceValuesV31ubiquitousItemDownloadingStatusSo015NSURLUbiquitousefG0aSgvg"),
    (3, "_$s10Foundation17_AsyncBytesBufferV06reloadD7AndNexts5UInt8VSgyYaKF"),
    (3, "_$s10Foundation17_AsyncBytesBufferV06reloadD7AndNexts5UInt8VSgyYaKFTu"),
    (5, "_$s10Foundation18AttributeContainerVACycfC"),
    (3, "_$s10Foundation18AttributeContainerVyACSDySo21NSAttributedStringKeyaypGcfC"),
    (3, "_$s10Foundation18IntegerFormatStyleV6localeACyxGAA6LocaleV_tcfC"),
    (3, "_$s10Foundation18IntegerFormatStyleVMn"),
    (2, "_$s10Foundation18IntegerFormatStyleVyxGAA09ParseablecD0AAMc"),
    (2, "_$s10Foundation18IntegerFormatStyleVyxGAA0cD0AAMc"),
    (7, "_$s10Foundation18_ErrorCodeProtocolMp"),
    (7, "_$s10Foundation18_ErrorCodeProtocolP01_B4TypeAC_AA21_BridgedStoredNSErrorTn"),
    (6, "_$s10Foundation18_ErrorCodeProtocolPAAE2teoiySbx_s0B0_ptFZ"),
    (7, "_$s10Foundation18_ErrorCodeProtocolPSQTb"),
    (2, "_$s10Foundation19PropertyListDecoderCMn"),
    (3, "_$s10Foundation19PropertyListEncoderC12outputFormatSo010NSPropertycF0VvsTj"),
    (7, "_$s10Foundation19PropertyListEncoderC6encodeyAA4DataVxKSERzlFTj"),
    (7, "_$s10Foundation19PropertyListEncoderCACycfc"),
    (7, "_$s10Foundation19PropertyListEncoderCMa"),
    (2, "_$s10Foundation20PredicateExpressionsO10ComparisonVMn"),
    (2, "_$s10Foundation20PredicateExpressionsO10ComparisonVy_xq_GAA08StandardB10ExpressionA2aGRzAaGR_rlMc"),
    (3, "_$s10Foundation20PredicateExpressionsO11build_Equal3lhs3rhsAC0E0Vy_xq_Gx_q_tAA0B10ExpressionRzAaJR_SQ6OutputRpzAKQy_ALRSr0_lFZ"),
    (3, "_$s10Foundation20PredicateExpressionsO13build_KeyPath4root03keyF0AC0eF0Vy_xq_Gx_sAGCy6OutputQzq_GtAA0B10ExpressionRzr0_lFZ"),
    (2, "_$s10Foundation20PredicateExpressionsO14build_NegationyAC0E0Vy_xGxAA0B10ExpressionRzSb6OutputRtzlFZ"),
    (2, "_$s10Foundation20PredicateExpressionsO14build_NotEqual3lhs3rhsAC0eF0Vy_xq_Gx_q_tAA0B10ExpressionRzAaJR_SQ6OutputRpzAKQy_ALRSr0_lFZ"),
    (2, "_$s10Foundation20PredicateExpressionsO16build_Comparison3lhs3rhs2opAC0E0Vy_xq_Gx_q_AC0E8OperatorOtAA0B10ExpressionRzAaMR_SL6OutputRpzANQy_AORSr0_lFZ"),
    (2, "_$s10Foundation20PredicateExpressionsO18ComparisonOperatorO11greaterThanyA2EmFWC"),
    (2, "_$s10Foundation20PredicateExpressionsO18ComparisonOperatorOMa"),
    (3, "_$s10Foundation20PredicateExpressionsO5EqualVMn"),
    (3, "_$s10Foundation20PredicateExpressionsO5EqualVy_xq_GAA08StandardB10ExpressionA2aGRzAaGR_rlMc"),
    (3, "_$s10Foundation20PredicateExpressionsO5ValueVMn"),
    (3, "_$s10Foundation20PredicateExpressionsO5ValueVy_xGAA08StandardB10ExpressionAASeRzSERzlMc"),
    (3, "_$s10Foundation20PredicateExpressionsO5ValueVy_xGAA0B10ExpressionAAMc"),
    (3, "_$s10Foundation20PredicateExpressionsO7KeyPathVMn"),
    (3, "_$s10Foundation20PredicateExpressionsO7KeyPathVy_xq_GAA08StandardB10ExpressionA2aGRzrlMc"),
    (3, "_$s10Foundation20PredicateExpressionsO7KeyPathVy_xq_GAA0B10ExpressionAAMc"),
    (2, "_$s10Foundation20PredicateExpressionsO8NegationVMn"),
    (2, "_$s10Foundation20PredicateExpressionsO8NegationVy_xGAA08StandardB10ExpressionA2aGRzrlMc"),
    (2, "_$s10Foundation20PredicateExpressionsO8NotEqualVMn"),
    (2, "_$s10Foundation20PredicateExpressionsO8NotEqualVy_xq_GAA08StandardB10ExpressionA2aGRzAaGR_rlMc"),
    (3, "_$s10Foundation20PredicateExpressionsO8VariableVMn"),
    (3, "_$s10Foundation20PredicateExpressionsO8VariableVy_xGAA08StandardB10ExpressionAAMc"),
    (3, "_$s10Foundation20PredicateExpressionsO8VariableVy_xGAA0B10ExpressionAAMc"),
    (3, "_$s10Foundation20PredicateExpressionsO9build_ArgyAC5ValueVy_xGxlFZ"),
    (3, "_$s10Foundation20PredicateExpressionsO9build_ArgyxxAA0B10ExpressionRzlFZ"),
    (3, "_$s10Foundation21NSKeyValueObservationC10invalidateyyFTj"),
    (2, "_$s10Foundation21NSKeyValueObservationCMa"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorMp"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorP4CodeAC_8RawValueSYs17FixedWidthIntegerTn"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorP4CodeAC_AA06_ErrorE8ProtocolTn"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorP4CodeAC_SYTn"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorP8_nsErrorSo0D0CvgTq"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorP8_nsErrorxSo0D0C_tcfCTq"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorPAA06CustomD0Tb"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorPAA26_ObjectiveCBridgeableErrorTb"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorPAAE012_getEmbeddedD0yXlSgyF"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorPAAE08_bridgedD0xSgSo0D0C_tcfC"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorPAAE13errorUserInfoSDySSypGvg"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorPAAE2eeoiySbx_xtFZ"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorPAAE4hash4intoys6HasherVz_tF"),
    (6, "_$s10Foundation21_BridgedStoredNSErrorPAAE8userInfoSDySSypGvg"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorPAAE9errorCodeSivg"),
    (7, "_$s10Foundation21_BridgedStoredNSErrorPSHTb"),
    (2, "_$s10Foundation22AttributeDynamicLookupO13dynamicMemberxs7KeyPathCyAA0B6ScopesO0A10AttributesVxG_tcAA016AttributedStringG0Rzluig"),
    (2, "_$s10Foundation22AttributeDynamicLookupO13dynamicMemberxs7KeyPathCyAA0B6ScopesO0A10AttributesVxG_tcAA016AttributedStringG0RzluipMV"),
    (2, "_$s10Foundation22AttributeDynamicLookupOMn"),
    (2, "_$s10Foundation24FloatingPointFormatStyleV6localeACyxGAA6LocaleV_tcfC"),
    (3, "_$s10Foundation24FloatingPointFormatStyleVMn"),
    (2, "_$s10Foundation24FloatingPointFormatStyleVyxGAA0dE0AAMc"),
    (2, "_$s10Foundation30NumberFormatStyleConfigurationO9PrecisionV14fractionLengthyAESiFZ"),
    (2, "_$s10Foundation30NumberFormatStyleConfigurationO9PrecisionV14fractionLengthyAExSXRzSi5BoundRtzlFZ"),
    (4, "_$s10Foundation30NumberFormatStyleConfigurationO9PrecisionVMa"),
    (4, "_$s10Foundation37_KeyValueCodingAndObservingPublishingPAASo8NSObjectCRbzrlE9publisher3for7optionsAeAE0bcF9PublisherVy_xqd__Gs0B4PathCyxqd__G_So05NSKeycF7OptionsVtlF"),
    (4, "_$s10Foundation3URLV12bookmarkData7options30includingResourceValuesForKeys10relativeToAA0D0VSo28NSURLBookmarkCreationOptionsV_ShySo16NSURLResourceKeyaGSgACSgtKF"),
    (4, "_$s10Foundation3URLV13DirectoryHintO13inferFromPathyA2EmFWC"),
    (4, "_$s10Foundation3URLV13DirectoryHintOMa"),
    (2, "_$s10Foundation3URLV15fileURLWithPath11isDirectory10relativeToACSSh_SbACSghtcfC"),
    (3, "_$s10Foundation3URLV21resolvingBookmarkData7options10relativeTo08bookmarkE7IsStaleAcA0E0Vh_So30NSURLBookmarkResolutionOptionsVACSghSbztKcfC"),
    (2, "_$s10Foundation3URLV23deleteLastPathComponentyyF"),
    (4, "_$s10Foundation3URLV34withUnsafeFileSystemRepresentationyxxSPys4Int8VGSgKXEKlF"),
    (3, "_$s10Foundation3URLV4host14percentEncodedSSSgSb_tF"),
    (3, "_$s10Foundation3URLV4userSSSgvg"),
    (4, "_$s10Foundation3URLV8fragmentSSSgvg"),
    (3, "_$s10Foundation3URLV8passwordSSSgvg"),
    (3, "_$s10Foundation3URLV9appending4path13directoryHintACx_AC09DirectoryF0OtSyRzlF"),
    (2, "_$s10Foundation4DataV10RealmSwift26_PersistableInsideOptionalADWP"),
    (4, "_$s10Foundation4DataV11descriptionSSvg"),
    (2, "_$s10Foundation4DataV11referencingACSo6NSDataCh_tcfC"),
    (3, "_$s10Foundation4DataV15_RepresentationO5countSivs"),
    (2, "_$s10Foundation4DataV9copyBytes2to5countySpys5UInt8VG_SitF"),
    (7, "_$s10Foundation4DateV026timeIntervalSinceReferenceB0Sdvg"),
    (2, "_$s10Foundation4DateV10RealmSwift12_PersistableADWP"),
    (2, "_$s10Foundation4DateV10RealmSwift26_PersistableInsideOptionalADWP"),
    (3, "_$s10Foundation4DateV11FormatStyleV04TimeD0V9shortenedAGvgZ"),
    (5, "_$s10Foundation4DateV13distantFutureACvgZ"),
    (3, "_$s10Foundation4DateV2geoiySbAC_ACtFZ"),
    (4, "_$s10Foundation4DateV2leoiySbAC_ACtFZ"),
    (3, "_$s10Foundation4DateV7compareySo18NSComparisonResultVACF"),
    (3, "_$s10Foundation4UUIDV19_bridgeToObjectiveCSo6NSUUIDCyF"),
    (5, "_$s10Foundation4UUIDV36_unconditionallyBridgeFromObjectiveCyACSo6NSUUIDCSgFZ"),
    (2, "_$s10Foundation4UUIDV4hash4intoys6HasherVz_tF"),
    (4, "_$s10Foundation6LocaleV10identifierSSvg"),
    (2, "_$s10Foundation6LocaleV10regionCodeSSSgvg"),
    (4, "_$s10Foundation6LocaleV12LanguageCodeV10identifierSSvg"),
    (5, "_$s10Foundation6LocaleV12LanguageCodeVMa"),
    (4, "_$s10Foundation6LocaleV12LanguageCodeVMn"),
    (2, "_$s10Foundation6LocaleV12currencyCodeSSSgvg"),
    (4, "_$s10Foundation6LocaleV12languageCodeSSSgvg"),
    (2, "_$s10Foundation6LocaleV15localizedString13forRegionCodeSSSgSS_tF"),
    (4, "_$s10Foundation6LocaleV15localizedString15forLanguageCodeSSSgSS_tF"),
    (3, "_$s10Foundation6LocaleV18preferredLanguagesSaySSGvgZ"),
    (4, "_$s10Foundation6LocaleV19autoupdatingCurrentACvgZ"),
    (3, "_$s10Foundation6LocaleV36_unconditionallyBridgeFromObjectiveCyACSo8NSLocaleCSgFZ"),
    (2, "_$s10Foundation6LocaleV6RegionV10identifierSSvg"),
    (3, "_$s10Foundation6LocaleV6RegionVMa"),
    (2, "_$s10Foundation6LocaleV6RegionVMn"),
    (2, "_$s10Foundation6LocaleV8CurrencyV10identifierSSvg"),
    (2, "_$s10Foundation6LocaleV8CurrencyVMa"),
    (2, "_$s10Foundation6LocaleV8CurrencyVMn"),
    (2, "_$s10Foundation6LocaleV8CurrencyVyAESScfC"),
    (4, "_$s10Foundation6LocaleV8LanguageV12languageCodeAC0cE0VSgvg"),
    (4, "_$s10Foundation6LocaleV8LanguageVMa"),
    (4, "_$s10Foundation6LocaleV8languageAC8LanguageVvg"),
    (2, "_$s10Foundation8CalendarV14MatchingPolicyOMa"),
    (2, "_$s10Foundation8CalendarV15SearchDirectionO7forwardyA2EmFWC"),
    (2, "_$s10Foundation8CalendarV15SearchDirectionOMa"),
    (2, "_$s10Foundation8CalendarV18RepeatedTimePolicyO5firstyA2EmFWC"),
    (2, "_$s10Foundation8CalendarV18RepeatedTimePolicyOMa"),
    (3, "_$s10Foundation8CalendarV4date4fromAA4DateVSgAA0E10ComponentsV_tF"),
    (2, "_$s10Foundation8CalendarV4date8byAdding2to18wrappingComponentsAA4DateVSgAA0iH0V_AISbtF"),
    (3, "_$s10Foundation8CalendarV6isDate_7equalTo13toGranularitySbAA0D0V_AhC9ComponentOtF"),
    (4, "_$s10Foundation8CalendarV6localeAA6LocaleVSgvs"),
    (4, "_$s10Foundation8CalendarV8timeZoneAA04TimeD0Vvs"),
    (4, "_$s10Foundation8CalendarV9ComponentO10weekOfYearyA2EmFWC"),
    (2, "_$s10Foundation8CalendarV9ComponentO11weekOfMonthyA2EmFWC"),
    (2, "_$s10Foundation8CalendarV9ComponentO17yearForWeekOfYearyA2EmFWC"),
    (2, "_$s10Foundation8CalendarV9ComponentO7weekdayyA2EmFWC"),
    (3, "_$s10Foundation8IndexSetV10integersInACSnySiG_tcfC"),
    (2, "_$s10Foundation8IndexSetV12makeIterators08IndexingE0VyACGyF"),
    (2, "_$s10Foundation8IndexSetV9RangeViewVMa"),
    (2, "_$s10Foundation8IndexSetV9RangeViewVSlAAMc"),
    (2, "_$s10Foundation8IndexSetV9rangeViewAC05RangeE0Vvg"),
    (2, "_$s10Foundation8IndexSetVACycfC"),
    (3, "_$s10Foundation8TimeZoneV10identifierACSgSSh_tcfC"),
    (2, "_$s10Foundation8TimeZoneV14secondsFromGMT3forSiAA4DateV_tF"),
    (2, "_$s10Foundation8TimeZoneV36_unconditionallyBridgeFromObjectiveCyACSo06NSTimeC0CSgFZ"),
    (2, "_$s10Foundation8URLErrorV4CodeV14dataNotAllowedAEvgZ"),
    (2, "_$s10Foundation8URLErrorV4CodeV15dnsLookupFailedAEvgZ"),
    (4, "_$s10Foundation8URLErrorV4CodeV17badServerResponseAEvgZ"),
    (3, "_$s10Foundation8URLErrorV4CodeV19cannotConnectToHostAEvgZ"),
    (2, "_$s10Foundation8URLErrorV4CodeV19resourceUnavailableAEvgZ"),
    (3, "_$s10Foundation8URLErrorV4CodeV21networkConnectionLostAEvgZ"),
    (2, "_$s10Foundation8URLErrorV4CodeV22notConnectedToInternetAEvgZ"),
    (2, "_$s10Foundation8URLErrorV4CodeV26userAuthenticationRequiredAEvgZ"),
    (2, "_$s10Foundation8URLErrorV4CodeV8rawValueSivg"),
    (4, "_$s10Foundation8URLErrorV4CodeV9cancelledAEvgZ"),
    (3, "_$s10Foundation8URLErrorV4CodeVMn"),
    (5, "_$s10Foundation8URLErrorV4CodeVSQAAMc"),
    (2, "_$s10Foundation8URLErrorVs5ErrorAAMc"),
    (3, "_$s10Foundation9PredicateVMn"),
    (3, "_$s10Foundation9PredicateVyACyxxQp_QPGAA08StandardB10Expression_pSb6OutputAA0bD0PRts_XPAA0B11ExpressionsO8VariableVy_xGxQpXEcfC"),
    (3, "_$sSB10FoundationE9formattedy12FormatOutputQyd__qd__0C5InputQyd__RszAA0C5StyleRd__lF"),
    (3, "_$sSBss17FixedWidthInteger14RawSignificandRpzrlE8_convert4fromx5value_Sb5exacttqd___tSzRd__lFZ"),
    (2, "_$sSByxSdcfCTj"),
    (5, "_$sSD15minimumCapacitySDyxq_GSi_tcfC"),
    (2, "_$sSD4KeysVyxq__GSlsMc"),
    (4, "_$sSD5IndexVMn"),
    (5, "_$sSD7_nativeSDyxq_Gs17_NativeDictionaryVyxq_Gn_tcfC"),
    (2, "_$sSD7isEmptySbvpMV"),
    (3, "_$sSD8IteratorVMn"),
    (2, "_$sSD8_VariantV20isUniquelyReferencedSbyF"),
    (3, "_$sSD8_VariantVMa"),
    (2, "_$sSDsSQR_rlE2eeoiySbSDyxq_G_ABtFZ"),
    (3, "_$sSDyxq_GSlsMc"),
    (2, "_$sSFyxSicfCTj"),
    (4, "_$sSH9hashValueSivgTj"),
    (2, "_$sSJ13_isLowercasedSbvg"),
    (2, "_$sSJ13_isUppercasedSbvg"),
    (4, "_$sSJ13hexDigitValueSiSgvg"),
    (3, "_$sSJSHsWP"),
    (2, "_$sSK17_StringProcessingSs11SubSequenceRtzrlE6starts4withSbqd___tAA14RegexComponentRd__lF"),
    (2, "_$sSM10FoundationSkRzrlE4sort5usingyqd___tAA14SortComparatorRd__8ComparedQyd__7ElementSTRtzlF"),
    (2, "_$sSMy7ElementQz5IndexQzciMTj"),
    (2, "_$sSNyxGSHsSHRzrlMc"),
    (2, "_$sSNyxGSksSxRzSZ6StrideRpzrlMc"),
    (2, "_$sSS10FoundationE11_charactersSSAA16AttributedStringV13CharacterViewV_tcfC"),
    (2, "_$sSS10FoundationE14contentsOfFileS2Sh_tKcfC"),
    (2, "_$sSS10FoundationE17LocalizationValueV11PlaceholderO3intyA2EmFWC"),
    (2, "_$sSS10FoundationE17LocalizationValueV11PlaceholderOMa"),
    (6, "_$sSS10FoundationE17LocalizationValueV13stringLiteralACSS_tcfC"),
    (2, "_$sSS10FoundationE17LocalizationValueV19StringInterpolationV06appendE011placeholder9specifieryAC11PlaceholderO_SStF"),
    (2, "_$sSS10FoundationE17LocalizationValueVyACSScfC"),
    (2, "_$sSS10FoundationE18StandardComparatorV09localizedB0ACvgZ"),
    (2, "_$sSS10FoundationE18StandardComparatorVMa"),
    (3, "_$sSS10FoundationE25localizedStringWithFormatyS2S_s7CVarArg_pdtFZ"),
    (2, "_$sSS10FoundationE6format6locale9argumentsS2Sh_AA6LocaleVSghSays7CVarArg_pGhtcfC"),
    (3, "_$sSS10FoundationE7cString8encodingSSSgSPys4Int8VG_SSAAE8EncodingVtcfC"),
    (3, "_$sSS10FoundationE8EncodingV10macOSRomanACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV11descriptionSSvg"),
    (2, "_$sSS10FoundationE8EncodingV11japaneseEUCACvgZ"),
    (4, "_$sSS10FoundationE8EncodingV13nonLossyASCIIACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV13windowsCP1250ACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV13windowsCP1251ACvgZ"),
    (3, "_$sSS10FoundationE8EncodingV13windowsCP1252ACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV13windowsCP1253ACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV13windowsCP1254ACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV14utf16BigEndianACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV14utf32BigEndianACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV17utf32LittleEndianACvgZ"),
    (3, "_$sSS10FoundationE8EncodingV2eeoiySbAC_ACtFZ"),
    (4, "_$sSS10FoundationE8EncodingV5utf16ACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV5utf32ACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV6symbolACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV7unicodeACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV8nextstepACvgZ"),
    (3, "_$sSS10FoundationE8EncodingV8rawValueSuvg"),
    (2, "_$sSS10FoundationE8EncodingV8shiftJISACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV9iso2022JPACvgZ"),
    (2, "_$sSS10FoundationE8EncodingV9isoLatin2ACvgZ"),
    (3, "_$sSS10FoundationE8EncodingVs23CustomStringConvertibleAAMc"),
    (2, "_$sSS10FoundationE9localizedSSAA23LocalizedStringResourceV_tcfC"),
    (2, "_$sSS15replaceSubrange_4withySnySS5IndexVG_xtSlRzSJ7ElementRtzlF"),
    (2, "_$sSS19stringInterpolationSSs013DefaultStringB0V_tcfC"),
    (4, "_$sSS21_builtinStringLiteral17utf8CodeUnitCount7isASCIISSBp_BwBi1_tcfC"),
    (2, "_$sSS5IndexV11utf16Offset2inABSi_xtcSyRzlufC"),
    (2, "_$sSS5IndexV12samePosition2inABSgSS8UTF8ViewV_tF"),
    (2, "_$sSS5IndexV12samePosition2inABSgSS_tF"),
    (3, "_$sSS6append10contentsOfySS_tF"),
    (3, "_$sSS9UTF16ViewV8IteratorV4nexts6UInt16VSgyF"),
    (2, "_$sSS9removeAll15keepingCapacityySb_tF"),
    (4, "_$sSSSLsWP"),
    (4, "_$sSSSmsMc"),
    (2, "_$sSSs23CustomStringConvertiblesWP"),
    (2, "_$sSSySSSshcfC"),
    (2, "_$sSTsE8reversedSay7ElementQzGyF"),
    (2, "_$sSVN"),
    (3, "_$sSW5countSivg"),
    (2, "_$sSWSTsWP"),
    (5, "_$sSYsSHRzSH8RawValueSYRpzrlE08_rawHashB04seedS2i_tF"),
    (5, "_$sSYsSHRzSH8RawValueSYRpzrlE4hash4intoys6HasherVz_tF"),
    (4, "_$sSa034_makeUniqueAndReserveCapacityIfNotB0yyFyXl_Ts5"),
    (2, "_$sSa10FoundationE26_forceBridgeFromObjectiveC_6resultySo7NSArrayC_SayxGSgztFZ"),
    (4, "_$sSa10FoundationE34_conditionallyBridgeFromObjectiveC_6resultSbSo7NSArrayC_SayxGSgztFZ"),
    (4, "_$sSa16_createNewBuffer14bufferIsUnique15minimumCapacity13growForAppendySb_SiSbtFyXl_Ts5"),
    (4, "_$sSa37_appendElementAssumeUniqueAndCapacity_03newB0ySi_xntFyXl_Ts5"),
    (2, "_$sSa5countSivpMV"),
    (2, "_$sSasSHRzlE9hashValueSivg"),
    (2, "_$sSayxGSHsSHRzlMc"),
    (3, "_$sSb10FoundationE34_conditionallyBridgeFromObjectiveC_6resultSbSo8NSNumberC_SbSgztFZ"),
    (5, "_$sSbSHsWP"),
    (4, "_$sSbs35_ExpressibleByBuiltinBooleanLiteralsWP"),
    (3, "_$sScG4next9isolationxSgScA_pSgYi_tYaF"),
    (3, "_$sScG4next9isolationxSgScA_pSgYi_tYaFTu"),
    (2, "_$sScG8IteratorVyx_GScIsMc"),
    (3, "_$sScMs11GlobalActorsMc"),
    (2, "_$sScP3lowScPvgZ"),
    (2, "_$sScP4highScPvgZ"),
    (3, "_$sScS10makeStream2of15bufferingPolicyScSyxG6stream_ScS12ContinuationVyx_G12continuationtxm_AG09BufferingE0Oyx__GtFZ"),
    (3, "_$sScS12ContinuationV15BufferingPolicyO15bufferingNewestyADyx__GSicAFmlFWC"),
    (4, "_$sScT2eeoiySbScTyxq_G_ABtFZ"),
    (3, "_$sScTss5NeverORszABRs_rlE5yieldyyYaFZ"),
    (3, "_$sScTss5NeverORszABRs_rlE5yieldyyYaFZTu"),
    (2, "_$sScs12ContinuationV11TerminationO9cancelledyADyxq___GAFms5ErrorR_r0_lFWC"),
    (2, "_$sScs12ContinuationV11YieldResultOMn"),
    (2, "_$sScs12ContinuationV13onTerminationyAB0C0Oyxq___GYbcSgvs"),
    (2, "_$sScs12ContinuationV15BufferingPolicyOMn"),
    (2, "_$sScsyxq_GScisMc"),
    (3, "_$sSd10FoundationE34_conditionallyBridgeFromObjectiveC_6resultSbSo8NSNumberC_SdSgztFZ"),
    (2, "_$sSd14_roundSlowPathyys25FloatingPointRoundingRuleOF"),
    (5, "_$sSd9hashValueSivg"),
    (5, "_$sSdSHsWP"),
    (2, "_$sSdSLsWP"),
    (3, "_$sSdSQsWP"),
    (3, "_$sSdySdSgSscfC"),
    (3, "_$sSf10FoundationE19_bridgeToObjectiveCSo8NSNumberCyF"),
    (2, "_$sSf10FoundationE26_forceBridgeFromObjectiveC_6resultySo8NSNumberC_SfSgztFZ"),
    (2, "_$sSf10FoundationE34_conditionallyBridgeFromObjectiveC_6resultSbSo8NSNumberC_SfSgztFZ"),
    (2, "_$sSf10FoundationE36_unconditionallyBridgeFromObjectiveCySfSo8NSNumberCSgFZ"),
    (2, "_$sSf9hashValueSivg"),
    (3, "_$sSfSBsMc"),
    (6, "_$sSfSHsWP"),
    (3, "_$sSfs7CVarArgsWP"),
    (2, "_$sSfySfSgSscfC"),
    (2, "_$sSh2eeoiySbShyxG_ABtFZ"),
    (3, "_$sSh6removeyxSgxF"),
    (2, "_$sSh9formUnionyyqd__n7ElementQyd__RszSTRd__lF"),
    (2, "_$sSh9removeAll15keepingCapacityySb_tF"),
    (6, "_$sShyShyxGqd__nc7ElementQyd__RszSTRd__lufC"),
    (2, "_$sShyxGSEsSERzrlMc"),
    (3, "_$sShyxGSesSeRzrlMc"),
    (2, "_$sSis25LosslessStringConvertiblesWP"),
    (2, "_$sSlsE3mapySayqd__Gqd__7ElementQzKXEKlF"),
    (2, "_$sSlsE6prefix5while11SubSequenceQzSb7ElementQzKXE_tKF"),
    (2, "_$sSlsE6suffix4from11SubSequenceQz5IndexQz_tF"),
    (2, "_$sSm17_StringProcessingSs11SubSequenceRtzrlE9replacing_4with15maxReplacementsxqd_0__qd__SitSlRd__AA14RegexComponentRd_0_SJ7ElementRtd__r0_lF"),
    (3, "_$sSmsE11removeFirst7ElementQzyF"),
    (2, "_$sSmsE14removeSubrangeyyqd__SXRd__5BoundQyd__5IndexRtzlF"),
    (3, "_$sSmyxqd__cSTRd__7ElementQyd__AARtzlufCTj"),
    (2, "_$sSo10OSLogStoreC0A0E10getEntries4with2at8matchings11AnySequenceVySo0A5EntryCGSo0A17EnumeratorOptionsV_So0A8PositionCSgSo11NSPredicateCSgtKF"),
    (3, "_$sSo12NSURLSessionC10FoundationE10AsyncBytesV04makeC8IteratorAE0F0VyF"),
    (3, "_$sSo12NSURLSessionC10FoundationE10AsyncBytesVMa"),
    (3, "_$sSo12NSURLSessionC10FoundationE5bytes3for8delegateAbCE10AsyncBytesV_So13NSURLResponseCtAC10URLRequestV_So0A12TaskDelegate_pSgtYaKF"),
    (3, "_$sSo12NSURLSessionC10FoundationE5bytes3for8delegateAbCE10AsyncBytesV_So13NSURLResponseCtAC10URLRequestV_So0A12TaskDelegate_pSgtYaKFTu"),
    (2, "_$sSo16RealmSwiftObjectC0aB00A15CollectionValueACMc"),
    (2, "_$sSo16RealmSwiftObjectC0aB00A9FetchableACMc"),
    (2, "_$sSo16RealmSwiftObjectC0aB012_PersistableACWP"),
    (2, "_$sSo16RealmSwiftObjectC0aB014ThreadConfinedACWP"),
    (2, "_$sSo16RealmSwiftObjectC0aB026_PersistableInsideOptionalACWP"),
    (2, "_$sSo16RealmSwiftObjectC0aB0E12objectSchemaAC0cE0Vvg"),
    (2, "_$sSo16RealmSwiftObjectC0aB0E5realmAC0A0VSgvg"),
    (8, "_$sSo17NSKeyedUnarchiverC10FoundationE16unarchivedObject7ofClass4fromxSgxm_AC4DataVtKSo8NSObjectCRbzSo8NSCodingRzlFZ"),
    (2, "_$sSo17NSKeyedUnarchiverC10FoundationE16unarchivedObject9ofClasses4fromypSgSayyXlXpG_AC4DataVtKFZ"),
    (2, "_$sSo17NSKeyedUnarchiverC10FoundationE31unarchiveTopLevelObjectWithDatayypSgAC0I0VKFZ"),
    (4, "_$sSo18NSAttributedStringC10FoundationEyAbC010AttributedB0VcfC"),
    (3, "_$sSo20NSNotificationCenterC10FoundationE13NotificationsC17makeAsyncIteratorAE0G0VyF"),
    (3, "_$sSo20NSNotificationCenterC10FoundationE13NotificationsC8IteratorV4nextAC12NotificationVSgyYaF"),
    (3, "_$sSo20NSNotificationCenterC10FoundationE13NotificationsC8IteratorV4nextAC12NotificationVSgyYaFTu"),
    (5, "_$sSo8NSNumberC10FoundationE12floatLiteralABSd_tcfC"),
    (2, "_$sSo8NSNumberC10FoundationE14booleanLiteralABSb_tcfC"),
    (8, "_$sSo8NSNumberC10FoundationE14integerLiteralABSi_tcfC"),
    (4, "_$sSo8NSObjectC10FoundationE26KeyValueObservingPublisherVMn"),
    (2, "_$sSo8_NSRangeV10FoundationE11descriptionSSvg"),
    (2, "_$sSo9NSDecimala10FoundationE11FormatStyleV8CurrencyV12currencyCodeSSvg"),
    (2, "_$sSo9NSDecimala10FoundationE11FormatStyleV8CurrencyV4code6localeAGSS_AC6LocaleVtcfC"),
    (2, "_$sSo9NSDecimala10FoundationE11FormatStyleV8CurrencyV6localeAC6LocaleVvg"),
    (2, "_$sSo9NSDecimala10FoundationE11FormatStyleV8CurrencyV9precisionyAgC06NumbercD13ConfigurationO9PrecisionVF"),
    (2, "_$sSo9NSDecimala10FoundationE11FormatStyleV8CurrencyVAcdCMc"),
    (3, "_$sSo9NSDecimala10FoundationE11FormatStyleV8CurrencyVMa"),
    (3, "_$sSo9NSDecimala10FoundationE14integerLiteralABSi_tcfC"),
    (2, "_$sSo9NSDecimala10FoundationE19_bridgeToObjectiveCSo0A6NumberCyF"),
    (3, "_$sSo9NSDecimala10FoundationE1doiyA2B_ABtFZ"),
    (3, "_$sSo9NSDecimala10FoundationE1loiySbAB_ABtFZ"),
    (2, "_$sSo9NSDecimala10FoundationE1moiyA2B_ABtFZ"),
    (3, "_$sSo9NSDecimala10FoundationE2eeoiySbAB_ABtFZ"),
    (2, "_$sSo9NSDecimala10FoundationE9formattedy12FormatOutputQzxAC0D5StyleRzAB0D5InputRtzlF"),
    (2, "_$sSo9NSDecimala10FoundationEyABSdcfC"),
    (2, "_$sSo9NSDecimala10FoundationEyABSicfC"),
    (2, "_$sSo9NSScannerC10FoundationE10scanStringySSSgSSF"),
    (2, "_$sSp10initialize2toyx_tF"),
    (2, "_$sSq3mapyqd__Sgqd__xKXEKlF"),
    (3, "_$sSs10uppercasedSSyF"),
    (2, "_$sSu10FoundationE19_bridgeToObjectiveCSo8NSNumberCyF"),
    (2, "_$sSuSHsWP"),
    (2, "_$sSus7CVarArgsWP"),
    (2, "_$sSw10copyMemory4fromySW_tF"),
    (2, "_$sSy10FoundationE18localizedUppercaseSSvg"),
    (2, "_$sSy10FoundationE37precomposedStringWithCanonicalMappingSSvg"),
    (3, "_$sSy10FoundationE7compare_7options5range6localeSo18NSComparisonResultVqd___So22NSStringCompareOptionsVSnySS5IndexVGSgAA6LocaleVSgtSyRd__lF"),
    (4, "_$sSy10FoundationE7folding7options6localeSSSo22NSStringCompareOptionsV_AA6LocaleVSgtF"),
    (3, "_$sSy12RegexBuilderSs11SubSequenceRtzrlE5split9separator9maxSplits25omittingEmptySubsequencesSaySsGSS_SiSbtF"),
    (3, "_$sSz10FoundationE9formattedSSyF"),
    (2, "_$sSz3ggeoiyyxz_qd__tSzRd__lFZTj"),
    (3, "_$ss10AnyKeyPathCMa"),
    (3, "_$ss10AnyKeyPathCMn"),
    (5, "_$ss10AnyKeyPathCSQsWP"),
    (2, "_$ss10ArraySliceVyxGSQsSQRzlMc"),
    (2, "_$ss10SetAlgebraP10isSuperset2ofSbx_tFTj"),
    (2, "_$ss10SetAlgebraP8containsySb7ElementQzFTj"),
    (2, "_$ss10SetAlgebraTL"),
    (2, "_$ss10_expectEnd2of2isyx_5IndexQztSlRzlF"),
    (4, "_$ss10debugPrint_9separator10terminatoryypd_S2StF"),
    (2, "_$ss11AnyHashableV10FoundationE19_bridgeToObjectiveCSo8NSObjectCyF"),
    (2, "_$ss11AnyHashableV10FoundationE36_unconditionallyBridgeFromObjectiveCyABSo8NSObjectCSgFZ"),
    (2, "_$ss11AnyHashableV4baseypvg"),
    (3, "_$ss11AnyIteratorVyAByxGxSgyccfC"),
    (4, "_$ss11CommandLineO10unsafeArgvSpySpys4Int8VGSgGvgZ"),
    (4, "_$ss11CommandLineO4argcs5Int32VvgZ"),
    (4, "_$ss11_StringGutsV16_foreignCopyUTF84intoSiSgSrys5UInt8VG_tF"),
    (3, "_$ss12IdentifiableP2id2IDQzvgTj"),
    (4, "_$ss12IdentifiableTL"),
    (3, "_$ss12LazySequenceVyxGSTsMc"),
    (2, "_$ss12Zip2SequenceV12makeIteratorAB0D0Vyxq__GyF"),
    (2, "_$ss12Zip2SequenceV8IteratorV4next7ElementQz_AFQy_tSgyF"),
    (4, "_$ss12_ArrayBufferV19_getElementSlowPathyyXlSiFyXl_Ts5"),
    (4, "_$ss12_ArrayBufferV20_consumeAndCreateNew14bufferIsUnique15minimumCapacity13growForAppendAByxGSb_SiSbtFyXl_Ts5"),
    (2, "_$ss12_SequenceBoxCMn"),
    (4, "_$ss13EncodingErrorO7ContextVMa"),
    (2, "_$ss13_UnsafeBitsetV4WordVN"),
    (4, "_$ss14PrefixSequenceVMn"),
    (4, "_$ss15ContiguousArrayV034_makeUniqueAndReserveCapacityIfNotD0yyFyXl_Ts5"),
    (4, "_$ss15ContiguousArrayV12_endMutationyyFyXl_Ts5"),
    (4, "_$ss15ContiguousArrayV15reserveCapacityyySiFyXl_Ts5"),
    (4, "_$ss15ContiguousArrayV36_reserveCapacityAssumingUniqueBuffer8oldCountySi_tFyXl_Ts5"),
    (4, "_$ss15ContiguousArrayV37_appendElementAssumeUniqueAndCapacity_03newD0ySi_xntFyXl_Ts5"),
    (2, "_$ss15ContinuousClockV3nowAB7InstantVvgZ"),
    (2, "_$ss15ContinuousClockV7InstantV8duration2tos8DurationVAD_tF"),
    (5, "_$ss15ContinuousClockV7InstantVs0C8ProtocolsMc"),
    (2, "_$ss15ContinuousClockVABycfC"),
    (6, "_$ss15InstantProtocolP8advanced2byx8DurationQz_tFTj"),
    (2, "_$ss15WritableKeyPathCMa"),
    (2, "_$ss15_AnySequenceBoxC4_mapySayqd__Gqd__xKXEKlFTj"),
    (6, "_$ss15_arrayForceCastySayq_GSayxGr0_lF"),
    (2, "_$ss16AsyncMapSequenceV8IteratorVyxq__GScIsMc"),
    (2, "_$ss17CustomReflectableP12customMirrors0D0VvgTj"),
    (3, "_$ss17_NativeDictionaryV12mutatingFind_8isUniques10_HashTableV6BucketV6bucket_Sb5foundtx_SbtF"),
    (2, "_$ss17_NativeDictionaryV16_unsafeInsertNew3key5valueyxn_q_ntF"),
    (4, "_$ss17_NativeDictionaryV7_insert2at3key5valueys10_HashTableV6BucketV_xnq_ntF"),
    (4, "_$ss17_NativeDictionaryV8capacityAByxq_GSi_tcfC"),
    (3, "_$ss17_NativeDictionaryV9insertNew3key5valueyxn_q_ntF"),
    (6, "_$ss17_NativeDictionaryV9removeAll8isUniqueySb_tF"),
    (3, "_$ss17_NativeDictionaryVAByxq_GycfC"),
    (4, "_$ss17_NativeDictionaryVMa"),
    (2, "_$ss17_assertionFailure__4file4line5flagss5NeverOs12StaticStringV_A2HSus6UInt32VtF"),
    (2, "_$ss17_dictionaryUpCastySDyq0_q1_GSDyxq_GSHRzSHR0_r2_lF"),
    (2, "_$ss18LazyFilterSequenceVyxGSKsSKRzrlMc"),
    (3, "_$ss18ReversedCollectionV8IteratorVMn"),
    (2, "_$ss18_DictionaryStorageCMa"),
    (2, "_$ss18_fatalErrorMessage__4file4line5flagss5NeverOs12StaticStringV_A2HSus6UInt32VtF"),
    (2, "_$ss19AsyncFilterSequenceVMn"),
    (2, "_$ss19AsyncFilterSequenceV_10isIncludedAByxGx_Sb7ElementQzYactcfC"),
    (2, "_$ss19AsyncFilterSequenceVyxGScisMc"),
    (2, "_$ss19PartialRangeThroughVMn"),
    (2, "_$ss19PartialRangeThroughVyxGSXsMc"),
    (2, "_$ss21_ClosureBasedSequenceVMn"),
    (4, "_$ss21_arrayConditionalCastySayq_GSgSayxGr0_lF"),
    (2, "_$ss22KeyedDecodingContainerV15decodeIfPresent_6forKeySfSgSfm_xtKF"),
    (5, "_$ss22KeyedDecodingContainerV15decodeIfPresent_6forKeys5Int32VSgAFm_xtKF"),
    (2, "_$ss22KeyedDecodingContainerV15decodeIfPresent_6forKeys6UInt64VSgAFm_xtKF"),
    (3, "_$ss22KeyedDecodingContainerV6decode_6forKeyS2fm_xtKF"),
    (4, "_$ss22KeyedDecodingContainerV6decode_6forKeys6UInt64VAFm_xtKF"),
    (2, "_$ss22KeyedEncodingContainerV10codingPathSays9CodingKey_pGvg"),
    (2, "_$ss22KeyedEncodingContainerV15encodeIfPresent_6forKeyySfSg_xtKF"),
    (5, "_$ss22KeyedEncodingContainerV15encodeIfPresent_6forKeyys5Int32VSg_xtKF"),
    (4, "_$ss22KeyedEncodingContainerV15encodeIfPresent_6forKeyys5Int64VSg_xtKF"),
    (3, "_$ss22KeyedEncodingContainerV15encodeIfPresent_6forKeyys6UInt64VSg_xtKF"),
    (7, "_$ss22KeyedEncodingContainerV6encode_6forKeyySd_xtKF"),
    (4, "_$ss22KeyedEncodingContainerV6encode_6forKeyySf_xtKF"),
    (2, "_$ss22KeyedEncodingContainerV6encode_6forKeyys5Int32V_xtKF"),
    (5, "_$ss22KeyedEncodingContainerV6encode_6forKeyys6UInt64V_xtKF"),
    (8, "_$ss22KeyedEncodingContainerVMa"),
    (4, "_$ss22_ContiguousArrayBufferV20_consumeAndCreateNew14bufferIsUnique15minimumCapacity13growForAppendAByxGSb_SiSbtFyXl_Ts5"),
    (3, "_$ss23ExpressibleByNilLiteralMp"),
    (3, "_$ss23ExpressibleByNilLiteralP03nilD0xyt_tcfCTq"),
    (2, "_$ss24ReferenceWritableKeyPathCMn"),
    (2, "_$ss25FloatingPointRoundingRuleO12awayFromZeroyA2BmFWC"),
    (2, "_$ss25FloatingPointRoundingRuleO15toNearestOrEvenyA2BmFWC"),
    (2, "_$ss25FloatingPointRoundingRuleO23toNearestOrAwayFromZeroyA2BmFWC"),
    (2, "_$ss25FloatingPointRoundingRuleO2upyA2BmFWC"),
    (2, "_$ss25FloatingPointRoundingRuleO4downyA2BmFWC"),
    (2, "_$ss26DefaultStringInterpolationV06appendC0yyxs06CustomB11ConvertibleRzs20TextOutputStreamableRzlF"),
    (4, "_$ss26DefaultStringInterpolationV13appendLiteralyySSF"),
    (2, "_$ss26DefaultStringInterpolationV15literalCapacity18interpolationCountABSi_SitcfC"),
    (4, "_$ss27ExpressibleByBooleanLiteralMp"),
    (4, "_$ss27ExpressibleByBooleanLiteralP07booleanD0x0cD4TypeQz_tcfCTq"),
    (4, "_$ss27ExpressibleByBooleanLiteralP0cD4TypeAB_s01_ab7BuiltincD0Tn"),
    (2, "_$ss28CustomDebugStringConvertibleP16debugDescriptionSSvgTj"),
    (2, "_$ss28SingleValueDecodingContainerP6decodeys5Int32VAEmKFTj"),
    (2, "_$ss28SingleValueDecodingContainerP6decodeys5Int64VAEmKFTj"),
    (2, "_$ss28SingleValueDecodingContainerP6decodeys6UInt64VAEmKFTj"),
    (3, "_$ss28SingleValueEncodingContainerP6encodeyySfKFTj"),
    (3, "_$ss28SingleValueEncodingContainerP6encodeyys4Int8VKFTj"),
    (3, "_$ss28SingleValueEncodingContainerP6encodeyys5Int16VKFTj"),
    (3, "_$ss28SingleValueEncodingContainerP6encodeyys5Int32VKFTj"),
    (4, "_$ss28SingleValueEncodingContainerP6encodeyys5Int64VKFTj"),
    (3, "_$ss28SingleValueEncodingContainerP6encodeyys5UInt8VKFTj"),
    (3, "_$ss28SingleValueEncodingContainerP6encodeyys6UInt16VKFTj"),
    (3, "_$ss28SingleValueEncodingContainerP6encodeyys6UInt32VKFTj"),
    (4, "_$ss28SingleValueEncodingContainerP6encodeyys6UInt64VKFTj"),
    (2, "_$ss2eeoiySbx_xtSYRzSQ8RawValueRpzlF"),
    (2, "_$ss30KeyedDecodingContainerProtocolP6decode_6forKeyqd__qd__m_0G0QztKSeRd__lFTj"),
    (2, "_$ss30KeyedDecodingContainerProtocolTL"),
    (2, "_$ss30KeyedEncodingContainerProtocolP6encode_6forKeyyqd___0G0QztKSERd__lFTj"),
    (2, "_$ss34CustomPlaygroundDisplayConvertibleMp"),
    (2, "_$ss34CustomPlaygroundDisplayConvertibleP21playgroundDescriptionypvgTj"),
    (2, "_$ss3absyxxSLRzs13SignedNumericRzlF"),
    (2, "_$ss3eeeoiySbyXlSg_ABtF"),
    (4, "_$ss3minyxx_xtSLRzlF"),
    (3, "_$ss3neeoiySbyXlSg_ABtF"),
    (2, "_$ss4Int8V10FoundationE19_bridgeToObjectiveCSo8NSNumberCyF"),
    (3, "_$ss4Int8VSHsWP"),
    (6, "_$ss5ClockP5sleep5until9tolerancey7InstantQz_8DurationQzSgtYaKFTj"),
    (6, "_$ss5ClockP5sleep5until9tolerancey7InstantQz_8DurationQzSgtYaKFTjTu"),
    (3, "_$ss5Int16V10FoundationE19_bridgeToObjectiveCSo8NSNumberCyF"),
    (3, "_$ss5Int16VSHsWP"),
    (2, "_$ss5Int16Vs7CVarArgsWP"),
    (2, "_$ss5Int32V10FoundationE19_bridgeToObjectiveCSo8NSNumberCyF"),
    (3, "_$ss5Int32VSHsWP"),
    (3, "_$ss5Int32Vs7CVarArgsWP"),
    (3, "_$ss5Int64VSHsWP"),
    (5, "_$ss5Int64Vs7CVarArgsWP"),
    (2, "_$ss5NeverO16CoreTransferable0C0ACWP"),
    (4, "_$ss5NeverO7SwiftUI4ViewACMc"),
    (3, "_$ss5SIMD2VMn"),
    (3, "_$ss5SIMD4VMn"),
    (2, "_$ss6HasherV5_hash4seed_S2i_SutFZ"),
    (3, "_$ss6MirrorV010superclassA0ABSgvg"),
    (3, "_$ss6MirrorVMn"),
    (2, "_$ss6MirrorV_8children12displayStyle22ancestorRepresentationABx_s13KeyValuePairsVySSypGAB07DisplayD0OSgAB08AncestorF0OtclufC"),
    (2, "_$ss6ResultO7CombineE9PublisherVMn"),
    (2, "_$ss6ResultO7CombineE9PublisherVyxq__GAcdCMc"),
    (2, "_$ss6UInt16VSHsWP"),
    (3, "_$ss7UnicodeO15GeneralCategoryO2eeoiySbAD_ADtFZ"),
    (2, "_$ss7UnicodeO15GeneralCategoryO6formatyA2DmFWC"),
    (3, "_$ss7UnicodeO15GeneralCategoryOMa"),
    (2, "_$ss7UnicodeO4UTF8O13ForwardParserV14_invalidLengths5UInt8VyF"),
    (2, "_$ss7UnicodeO4UTF8O13ForwardParserVN"),
    (2, "_$ss7UnicodeO4UTF8O13ForwardParserVs10_UTFParsersMc"),
    (2, "_$ss7UnicodeO6ScalarV10PropertiesV11isLowercaseSbvg"),
    (2, "_$ss7UnicodeO6ScalarV10PropertiesV11isUppercaseSbvg"),
    (2, "_$ss7UnicodeO6ScalarV10PropertiesV12isAlphabeticSbvg"),
    (3, "_$ss7UnicodeO6ScalarV10PropertiesV15generalCategoryAB07GeneralE0Ovg"),
    (2, "_$ss7UnicodeO6ScalarV10PropertiesV16uppercaseMappingSSvg"),
    (2, "_$ss7UnicodeO6ScalarV10PropertiesV7isCasedSbvg"),
    (5, "_$ss7UnicodeO6ScalarV10PropertiesVMa"),
    (5, "_$ss7UnicodeO6ScalarV10propertiesAD10PropertiesVvg"),
    (2, "_$ss8DurationV1loiySbAB_ABtFZ"),
    (6, "_$ss8DurationV7secondsyABSdFZ"),
    (2, "_$ss8DurationVMn"),
    (3, "_$ss9TaskLocalC12wrappedValueAByxGx_tcfc"),
    (2, "_$ss9TaskLocalC3getxyF"),
    (3, "_$ss9TaskLocalCMn"),
    (2, "_swift_arrayAssignWithTake"),
    (2, "_swift_conformsToProtocol2"),
    (2, "_swift_deallocUninitializedObject"),
    (2, "_swift_dynamicCastMetatypeUnconditional"),
    (3, "_swift_dynamicCastTypeToObjCProtocolConditional"),
    (3, "_swift_getExtendedFunctionTypeMetadata"),
    (2, "_swift_getObjCClassFromObject"),
    (5, "_swift_getOpaqueTypeConformance2"),
    (4, "_swift_getOpaqueTypeMetadata2"),
    (5, "_swift_getTypeByMangledNameInContext2"),
    (5, "_swift_getTypeByMangledNameInContextInMetadataState2"),
    (2, "_swift_isUniquelyReferenced_nonNull"),
    (3, "_swift_release_x1"),
    (3, "_swift_release_x10"),
    (2, "_swift_release_x11"),
    (3, "_swift_release_x19"),
    (2, "_swift_release_x2"),
    (3, "_swift_release_x20"),
    (3, "_swift_release_x21"),
    (3, "_swift_release_x22"),
    (3, "_swift_release_x23"),
    (3, "_swift_release_x24"),
    (3, "_swift_release_x25"),
    (3, "_swift_release_x26"),
    (3, "_swift_release_x27"),
    (3, "_swift_release_x28"),
    (3, "_swift_release_x3"),
    (4, "_swift_release_x8"),
    (3, "_swift_release_x9"),
    (3, "_swift_retain_x1"),
    (3, "_swift_retain_x10"),
    (2, "_swift_retain_x11"),
    (3, "_swift_retain_x19"),
    (3, "_swift_retain_x2"),
    (4, "_swift_retain_x20"),
    (3, "_swift_retain_x21"),
    (3, "_swift_retain_x22"),
    (3, "_swift_retain_x23"),
    (3, "_swift_retain_x24"),
    (3, "_swift_retain_x25"),
    (3, "_swift_retain_x26"),
    (3, "_swift_retain_x27"),
    (3, "_swift_retain_x28"),
    (2, "_swift_retain_x4"),
    (2, "_swift_retain_x5"),
    (4, "_swift_retain_x8"),
    (3, "_swift_retain_x9"),
    (3, "_swift_runtimeSupportsNoncopyableTypes"),
    (4, "_swift_setAtReferenceWritableKeyPath"),
    (2, "_swift_task_deinitOnExecutor"),
    (5, "_swift_task_future_wait_throwing"),
    (6, "_swift_task_getMainExecutor"),
    (3, "_swift_task_isCancelledWithFlags"),
    (2, "_swift_task_localValueGet"),
    (2, "_swift_task_localValuePop"),
    (2, "_swift_task_localValuePush"),
    (5, "_swift_unknownObjectUnownedDestroy"),
    (5, "_swift_unknownObjectUnownedInit"),
    (5, "_swift_unknownObjectUnownedLoadStrong"),
    (3, "_swift_weakCopyAssign"),
    (3, "_swift_weakCopyInit"),
    (3, "_swift_weakTakeAssign"),
    (3, "_swift_weakTakeInit"),
)

TEMPLATE = r"""
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ina_internal.h"

/* Same object-header convention as swift_stdlib.c / objc.c:
   [refcount][magic][isa/metadata][payload...] */
#define INA_SFC_MAGIC 0x696e614f626a21L

static int ina_sfc_has_header(const void *obj) {
    return obj && !((uintptr_t)obj & 7) &&
           (uintptr_t)obj >= 0x10000 &&
           (uintptr_t)obj < ((uintptr_t)1 << 48) &&
           ((const long *)obj)[-1] == INA_SFC_MAGIC;
}
void *ina_sfc_retain(void *obj) {
    if (ina_sfc_has_header(obj))
        ina_set_refcount(obj, ina_refcount(obj) + 1);
    return obj;
}
void ina_sfc_release(void *obj) {
    if (!ina_sfc_has_header(obj)) return;
    long count = ina_refcount(obj) - 1;
    ina_set_refcount(obj, count);
    if (count <= 0) free(((char *)obj) - 16);
}

/* _swift_retain_xN/_swift_release_xN: object (and retain result) in
   xN, every other register preserved, as the compiler expects
   (same pattern as objc_retain_xN in objc_c_surface.c). */
#if defined(__aarch64__)
#define INA_SFC_X_HELPER(name, reg, fn, keep_result) \
    __asm__(".text\n" \
            ".globl " #name "\n" \
            ".type " #name ", %function\n" \
            #name ":\n" \
            "  stp x29, x30, [sp, #-0xd0]!\n" \
            "  mov x29, sp\n" \
            "  stp x0, x1, [sp, #0x10]\n" \
            "  stp x2, x3, [sp, #0x20]\n" \
            "  stp x4, x5, [sp, #0x30]\n" \
            "  stp x6, x7, [sp, #0x40]\n" \
            "  stp x8, x9, [sp, #0x50]\n" \
            "  stp x10, x11, [sp, #0x60]\n" \
            "  stp x12, x13, [sp, #0x70]\n" \
            "  stp x14, x15, [sp, #0x80]\n" \
            "  stp d0, d1, [sp, #0x90]\n" \
            "  stp d2, d3, [sp, #0xa0]\n" \
            "  stp d4, d5, [sp, #0xb0]\n" \
            "  stp d6, d7, [sp, #0xc0]\n" \
            "  mov x0, " #reg "\n" \
            "  bl " #fn "\n" \
            "  mov x16, x0\n" \
            "  ldp x0, x1, [sp, #0x10]\n" \
            "  ldp x2, x3, [sp, #0x20]\n" \
            "  ldp x4, x5, [sp, #0x30]\n" \
            "  ldp x6, x7, [sp, #0x40]\n" \
            "  ldp x8, x9, [sp, #0x50]\n" \
            "  ldp x10, x11, [sp, #0x60]\n" \
            "  ldp x12, x13, [sp, #0x70]\n" \
            "  ldp x14, x15, [sp, #0x80]\n" \
            "  ldp d0, d1, [sp, #0x90]\n" \
            "  ldp d2, d3, [sp, #0xa0]\n" \
            "  ldp d4, d5, [sp, #0xb0]\n" \
            "  ldp d6, d7, [sp, #0xc0]\n" \
            "  ldp x29, x30, [sp], #0xd0\n" \
            keep_result \
            "  ret\n")
#define INA_SFC_RETAIN_X(n) INA_SFC_X_HELPER(ina_sfc_retain_x##n, x##n, \
                                             ina_sfc_retain, \
                                             "  mov x" #n ", x16\n")
#define INA_SFC_RELEASE_X(n) INA_SFC_X_HELPER(ina_sfc_release_x##n, x##n, \
                                              ina_sfc_release, "")
#else
#define INA_SFC_RETAIN_X(n) \
    static void *ina_sfc_retain_x##n(void *o) { return ina_sfc_retain(o); }
#define INA_SFC_RELEASE_X(n) \
    static void ina_sfc_release_x##n(void *o) { ina_sfc_release(o); }
#endif
__X_HELPERS__

struct InaSfcPair { long first; long second; };

static long ina_sfc_return_false(long a0, long a1) {
    (void)a0; (void)a1; return 0;
}
static void *ina_sfc_return_null(long a0, long a1, long a2, long a3) {
    (void)a0; (void)a1; (void)a2; (void)a3; return NULL;
}
static long ina_sfc_noop(long a0, long a1, long a2, long a3) {
    (void)a0; (void)a1; (void)a2; (void)a3; return 0;
}
static void *ina_sfc_identity(void *obj, void *target) {
    (void)target; return obj; /* unconditional cast: assume success */
}
static long ina_sfc_is_unique_nonnull(void *obj) {
    /* Foreign objects report not-unique: the copy path is the safe one. */
    return ina_sfc_has_header(obj) && ina_refcount(obj) == 1;
}
static void ina_sfc_dealloc_uninitialized(void *obj, long size, long align) {
    (void)size; (void)align;
    if (ina_sfc_has_header(obj)) free(((char *)obj) - 16);
}
static void *ina_sfc_objc_class_from_object(void *obj) {
    if (!obj || ((uintptr_t)obj & 1)) return NULL;
    return *(void **)obj;
}
static void *ina_sfc_main_executor(void) {
    /* Identity token only; no executor scheduling is implemented. */
    static long executor[8];
    return executor;
}
static struct InaSfcPair ina_sfc_metadata_pair(long a0, long a1,
                                               long a2, long a3) {
    /* (metadata, state=0 complete). One shared fake metadata: the
       type identity is NOT distinguished per descriptor/name. */
    (void)a0; (void)a1; (void)a2; (void)a3;
    struct InaSfcPair r = {
        (long)(uintptr_t)ina_fake_metadata("ina_sfc_metadata_pair"), 0 };
    return r;
}
/* Weak/unowned slots are one word holding the object pointer
   (no side table), matching swift_stdlib.c. */
static void *ina_sfc_weak_copy(void **dest, void **src) {
    if (dest) *dest = src ? *src : NULL;
    return dest;
}
static void *ina_sfc_weak_take(void **dest, void **src) {
    if (dest) *dest = src ? *src : NULL;
    if (src) *src = NULL;
    return dest;
}
static void *ina_sfc_unowned_init(void **ref, void *obj) {
    if (ref) *ref = obj;
    return ref;
}
static void ina_sfc_unowned_destroy(void **ref) {
    if (ref) *ref = NULL;
}
static void *ina_sfc_unowned_load_strong(void **ref) {
    if (!ref || !*ref) return NULL;
    if (ina_sfc_has_header(*ref)) {
        if (ina_refcount(*ref) <= 0) { *ref = NULL; return NULL; }
        return ina_sfc_retain(*ref);
    }
    return *ref; /* foreign object: liveness cannot be verified */
}
"""


def classify(sym):
    if sym in RUNTIME_IMPLS:
        return "runtime", "runtime entry point (conservative real)"
    m = re.fullmatch(r"_swift_(retain|release)_x(\d+)", sym)
    if m:
        return m.group(1) + "_x", "register retain/release (real)"
    for suffix, _enum, label in DESCRIPTOR_KINDS:
        if sym.endswith(suffix):
            return suffix, label
    if sym.endswith("Ma"):
        return "Ma", "metadata accessor"
    if sym in REAL_BODIES:
        return "real", "public raw value (real)"
    if sym in REAL_DOUBLE_IDENTITY:
        return "real-double", "Double identity getter (real)"
    if sym.endswith("vM"):
        return "addressor", "mutable addressor (zeroed storage)"
    return "stub", "function (zero stub)"


def main(argv):
    repo = Path(__file__).resolve().parent.parent
    dst = Path(argv[1]) if len(argv) > 1 else \
        repo / "src" / "swift_foundation_common.c"
    syms = [name for _count, name in CATALOG_COMMON_SYMBOLS]
    if len(set(syms)) != len(syms):
        sys.exit("duplicate symbols in CATALOG_COMMON_SYMBOLS")
    bad = [s for s in syms
           if not re.fullmatch(r"(_\$s[A-Za-z0-9_]+|_swift[A-Za-z0-9_]+)", s)]
    if bad:
        sys.exit(f"error: unexpected symbol shape: {bad}")
    for table in (REAL_BODIES, REAL_DOUBLE_IDENTITY, RUNTIME_IMPLS):
        missing = [s for s in table if s not in syms]
        if missing:
            sys.exit(f"error: real-body symbol not in list: {missing}")

    cats = [classify(s) for s in syms]
    counts = collections.Counter(c for c, _ in cats)

    # Per-register retain/release helpers actually referenced.
    x_helpers = []
    for sym, (cat, _label) in zip(syms, cats):
        m = re.fullmatch(r"_swift_(retain|release)_x(\d+)", sym)
        if m:
            macro = "INA_SFC_RETAIN_X" if m.group(1) == "retain" \
                else "INA_SFC_RELEASE_X"
            decl = f"{macro}({m.group(2)});"
            if decl not in x_helpers:
                x_helpers.append(decl)
    x_decls = []
    for sym, (cat, _label) in zip(syms, cats):
        m = re.fullmatch(r"_swift_(retain|release)_x(\d+)", sym)
        if m:
            fn = f"ina_sfc_{m.group(1)}_x{m.group(2)}"
            decl = f"extern void *{fn}(void *);" if m.group(1) == "retain" \
                else f"extern void {fn}(void *);"
            if decl not in x_decls:
                x_decls.append(decl)

    out = []
    out.append(f"""\
/* GENERATED by scripts/gen-swift-foundation-common.py -- do not edit.
   Regenerate: scripts/gen-swift-foundation-common.py
   Clean-room general Swift/Foundation surface missing in >= 2 catalog
   apps (see generator for provenance): {len(syms)} mangled symbols,
   implemented by us from the public API/mangling surface only.
   No Apple code or bytes.
 *
 * HONEST LIMITS, by design (same convention as swift_foundation.c):
 * - Descriptor symbols are static descriptor objects: distinct,
 *   non-NULL, writable identity tokens carrying kind + mangled name.
 *   NOT Swift ABI descriptor layout; dereferencing descriptor
 *   internals will not work, identity comparison will.
 * - Metadata accessors (Ma) return ina_fake_metadata(name).
 * - Mutable addressors (vM) return per-symbol zeroed writable storage.
 * - Real: CocoaError/URLError/String.Encoding raw values, Date and
 *   Measurement Double identity getters, _swift_retain_xN/release_xN
 *   (register-preserving, header refcount), weak/unowned slot copy,
 *   isUniquelyReferenced_nonNull (foreign = not unique), and the
 *   conservative runtime bodies in the template (NULL conformance,
 *   shared fake metadata pair, main-executor identity token).
 * - Every other function is a stub returning a zeroed two-word
 *   result, ignoring arguments. No sret/FP/error-register or
 *   Foundation/stdlib semantics are claimed for stubs. */""")
    x_block = "\n".join(
        ["#if defined(__aarch64__)"] + x_decls + ["#endif"] + x_helpers)
    out.append(TEMPLATE.replace("__X_HELPERS__", x_block).strip())
    out.append("")
    out.append("enum InaSfcDescriptorKind {")
    out.append("    INA_SFC_KIND_ACCESSOR = 1,")
    for i, (suffix, enum, label) in enumerate(DESCRIPTOR_KINDS):
        out.append(f"    INA_SFC_KIND_{enum} = {i + 2}, /* {suffix}: {label} */")
    out.append("};")
    out.append("")
    out.append("struct InaSfcDescriptor {")
    out.append("    long kind;")
    out.append("    const char *name;")
    out.append("    long reserved[6];")
    out.append("};")
    out.append("")

    desc_id = {}
    for i, (sym, (cat, label)) in enumerate(zip(syms, cats)):
        if cat in KIND_ENUM:
            desc_id[sym] = f"ina_sfc_desc_{i}"
            out.append(
                f"static struct InaSfcDescriptor ina_sfc_desc_{i} = "
                f"{{ INA_SFC_KIND_{KIND_ENUM[cat]}, \"{sym}\", {{0}} }};"
                f" /* {label} */")
    out.append("")
    for i, (sym, (cat, _label)) in enumerate(zip(syms, cats)):
        if cat == "addressor":
            out.append(f"static long ina_sfc_storage_{i}[8];"
                       f" /* addressor storage: {sym} */")
    out.append("")

    fn_id = {}
    for i, (sym, (cat, label)) in enumerate(zip(syms, cats)):
        if cat in KIND_ENUM:
            continue
        if cat == "runtime":
            fn_id[sym] = RUNTIME_IMPLS[sym]
            continue
        m = re.fullmatch(r"_swift_(retain|release)_x(\d+)", sym)
        if m:
            fn_id[sym] = f"ina_sfc_{m.group(1)}_x{m.group(2)}"
            continue
        fn_id[sym] = f"ina_sfc_fn_{i}"
        if cat == "Ma":
            out.append(
                f"static void *ina_sfc_fn_{i}(long a0, long a1, long a2, long a3) "
                f"{{ (void)a0; (void)a1; (void)a2; (void)a3; "
                f"return ina_fake_metadata(\"{sym}\"); }}"
                f" /* {label}: {sym} */")
        elif cat == "real":
            out.append(f"static long ina_sfc_fn_{i}(long a0) "
                       f"{{ (void)a0; {REAL_BODIES[sym]} }}"
                       f" /* {label}: {sym} */")
        elif cat == "real-double":
            out.append(f"static double ina_sfc_fn_{i}(double v) "
                       f"{{ return v; }} /* {label}: {sym} */")
        elif cat == "addressor":
            out.append(
                f"static void *ina_sfc_fn_{i}(long a0, long a1, long a2, long a3) "
                f"{{ (void)a0; (void)a1; (void)a2; (void)a3; "
                f"return ina_sfc_storage_{i}; }} /* {label}: {sym} */")
        else:
            out.append(
                f"static struct InaSfcPair ina_sfc_fn_{i}"
                f"(long a0, long a1, long a2, long a3) "
                f"{{ (void)a0; (void)a1; (void)a2; (void)a3; "
                f"struct InaSfcPair r = {{0, 0}}; return r; }}"
                f" /* {label}: {sym} */")
    out.append("")
    out.append("struct InaSym { const char *name; void *addr; };")
    out.append("const struct InaSym ina_swift_foundation_common_symbols[] = {")
    for i, (sym, (cat, _label)) in enumerate(zip(syms, cats)):
        addr = f"&{desc_id[sym]}" if cat in KIND_ENUM else fn_id[sym]
        apps = CATALOG_COMMON_SYMBOLS[i][0]
        out.append(f"    {{\"{sym}\", (void *){addr}}}, /* {i} {cat} apps={apps} */")
    out.append("    {NULL, NULL},")
    out.append("};")
    out.append("const int ina_swift_foundation_common_symbol_count =")
    out.append("    (int)(sizeof(ina_swift_foundation_common_symbols) /")
    out.append("          sizeof(ina_swift_foundation_common_symbols[0])) - 1;")
    out.append("_Static_assert(sizeof(ina_swift_foundation_common_symbols) /")
    out.append(f"               sizeof(ina_swift_foundation_common_symbols[0]) == {len(syms) + 1},")
    out.append(f"               \"expected {len(syms)} symbols + NULL sentinel\");")
    out.append("")

    dst.write_text("\n".join(out))
    total_desc = sum(counts[s] for s, _, _ in DESCRIPTOR_KINDS)
    print(f"wrote {dst}: {len(syms)} symbols")
    print(f"  descriptor total {total_desc}")
    print(f"  Ma accessor      {counts['Ma']}")
    print(f"  real/raw+double  {counts['real'] + counts['real-double']}")
    print(f"  runtime real     {counts['runtime'] + counts['retain_x'] + counts['release_x']}")
    print(f"  addressor        {counts['addressor']}")
    print(f"  stub function    {counts['stub']}")
    assert (total_desc + counts["Ma"] + counts["real"]
            + counts["real-double"] + counts["runtime"]
            + counts["retain_x"] + counts["release_x"]
            + counts["addressor"] + counts["stub"] == len(syms))


if __name__ == "__main__":
    main(sys.argv)
