"""Compile editable extracted techniques to bounded native action catalogs.

Selection and action ownership follow the native runtime's verified shared
policy. This does not execute source instruction streams or supply combat AI.
"""
import argparse,json,math
from pathlib import Path
from native_scene_assets import require

FIELDS=[('parameter_index',255),('flags_01',255),('flags_02',255),('parameter_u8_03',255),
        ('parameter_u16_04',65535),('angle_degrees_06',65535),('parameter_u16_08',65535),
        ('angle_degrees_0a',65535),('parameter_u16_0c',65535),('flags_0e',255),('parameter_u8_0f',255)]


def compile_catalog(source,progress_defaults=False):
    require(source['format']=='radiata.native-technique-source.v1','Unsupported technique document')
    sections=source['sections'];require(0<len(sections)<=256,'Invalid technique section count')
    def integer(value,maximum=255):
        require(type(value) is int and 0<=value<=maximum,'Invalid native technique integer');return str(value)
    def vector(values,count):
        require(len(values)==count,'Invalid native technique vector extent');return ' '.join(integer(v) for v in values)
    rows=['RADIATA_COMBAT_TECHNIQUES_V1',f'{int(progress_defaults)} {len(sections)}'];total=0
    for s in sections:
        maximum=s['action_upper_bound'];count=s['combo_count']
        rows.append('section '+vector(s['selectors'],3)+' '+integer(maximum)+' '+integer(count))
        rows.append('defaults '+vector(s['default_actions'],5))
        require(len(s['combo_matrix'])==count,'Invalid native combo rows')
        combos=[v for row in s['combo_matrix'] for v in row]
        for row in s['combo_matrix']:vector(row,count+1)
        rows.append('combos '+vector(combos,count*(count+1)))
        actions=s['actions'];require((maximum==0)==(len(actions)==0),'Invalid native action extent')
        rows.append('actions '+integer(len(actions)));last=-1
        for a in actions:
            require(last<a['action']<maximum,'Invalid native action order');last=a['action']
            parameters=a['parameters'];total+=len(parameters);require(total<=65536,'Native attack budget exceeded')
            rows.append('action '+integer(a['action'],65535)+' '+integer(a['flags_03'])+' '+vector(a['metadata'],12)+' '+integer(len(parameters)))
            for i,p in enumerate(parameters):
                require(p['parameter_index']==i,'Sparse attack parameters are unresolved')
                fields=[integer(p[k],bound) for k,bound in FIELDS]
                for k in ('parameter_float_10','parameter_float_14'):
                    value=p[k];require(type(value) in (int,float) and math.isfinite(value) and abs(value)<=3.402823466e38,'Invalid native technique float')
                    fields.append(format(value,'.9g'))
                fields += [integer(p[k],65535) for k in ('parameter_u16_18','parameter_u16_1a')]
                pairs=p['effect_pairs'];require(len(pairs)==4 and all(len(v)==2 for v in pairs),'Invalid native technique effects')
                fields += [integer(v,0xffffffff) for pair in pairs for v in pair]
                rows.append('parameter '+' '.join(fields))
    if 'reaction_weights' in source:rows.append('reaction_weights '+vector(source['reaction_weights'],13))
    return ('\n'.join(rows)+'\n').encode('ascii')
