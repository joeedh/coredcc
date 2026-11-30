/**
 * The TS layer's string unions against the bound enums whose item names they are, checked by
 * tsc (run.mjs): a union that drifts from its enum fails to type-check. Nothing here runs.
 */
import type {ChannelSpec, LayoutIssue, LayoutSeverity, PathKind, PathMeta, PropKind, PropSubtype, SceneResults, UnitFamily} from 'coredcc-script'
import type {EvalStatus} from 'coredcc-script'
import type {LayoutSeverity as BoundLayoutSeverity} from 'coredcc-gen/coredcc/LayoutSeverity'
import type {PropKind as BoundPropKind} from 'coredcc-gen/coredcc/PropKind'
import type {PropSubtype as BoundPropSubtype} from 'coredcc-gen/coredcc/PropSubtype'
import type {UnitFamily as BoundUnitFamily} from 'coredcc-gen/coredcc/UnitFamily'
import type {EvalStatus as BoundEvalStatus} from 'coredcc-gen/coredcc/EvalStatus'

type Equal<A, B> = (<T>() => T extends A ? 1 : 2) extends <T>() => T extends B ? 1 : 2 ? true : false
const check = <T extends true>(_: T) => {}

check<Equal<PropKind, keyof typeof BoundPropKind>>(true)
check<Equal<Exclude<PathKind, 'Struct' | 'Component' | 'EnumKey' | 'Length'>, PropKind>>(true)
check<Equal<PropSubtype, keyof typeof BoundPropSubtype>>(true)
check<Equal<UnitFamily, keyof typeof BoundUnitFamily>>(true)
check<Equal<LayoutSeverity, keyof typeof BoundLayoutSeverity>>(true)

check<Equal<NonNullable<PathMeta['subtype']>, PropSubtype>>(true)
check<Equal<NonNullable<PathMeta['unit']>, UnitFamily>>(true)
check<Equal<NonNullable<ChannelSpec['subtype']>, PropSubtype>>(true)
check<Equal<NonNullable<ChannelSpec['unit']>, UnitFamily>>(true)
check<Equal<LayoutIssue['severity'], LayoutSeverity>>(true)
check<Equal<SceneResults['status'], BoundEvalStatus[]>>(true)
check<Equal<SceneResults['status'][number], EvalStatus>>(true)
