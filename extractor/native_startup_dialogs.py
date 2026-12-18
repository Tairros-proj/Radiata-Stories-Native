"""Native data translation of the card-dialog choice substate.

Unlike title/display-confirm, this caller is C++-style logic in the original
overlay, not EVD data. This small declarative port uses the SAME native script
handler; it is not a second UI renderer. It owns only choice, cursor and timeout,
not card detection, save I/O, prompt text, or the enclosing startup lifecycle.
Original anchors: 0x384f74..0x384fc4, 0x385080..0x385268.
"""
import argparse
import json
from pathlib import Path
from native_scene_script import compile_program


def card_choice():
    code, labels, patches = [], {}, []
    def label(name): labels[name]=len(code)
    def emit(op, name='', integers=(), numbers=(), target=None, batch=True):
        code.append(dict(op=op,batch=batch,target=0,name=name,integers=list(integers),numbers=list(numbers)))
        if target is not None:patches.append((len(code)-1,target))
    def cursor(first):
        # Source policy 0x18 = markers + replace; NO child clock propagation.
        # Zero speed holds a selected pose. Marker 3 is absent and resolves to
        # the animation duration, but does not move because speed is zero.
        emit('play','EVA_CapCursor',[1,0,0,0,1],[first,first+1,0])
    emit('branch_variable',integers=[1000,1,0],target='yes_initial')
    cursor(2);emit('jump',target='begin')
    label('yes_initial');cursor(1)
    label('begin');emit('reset_timer');emit('start_timer',numbers=[1800])
    label('loop');emit('yield',batch=False)
    emit('branch_buttons',integers=[0x20,0,0],target='right')
    emit('branch_buttons',integers=[0x80,0,0],target='left')
    emit('branch_buttons',integers=[0x4000,0,0],target='finish')
    emit('branch_variable',integers=[1100,0,0],target='finish')
    emit('jump',target='loop')
    label('right');emit('branch_variable',integers=[1000,1,0],target='loop')
    cursor(1);emit('set_variable',integers=[1000,1]);emit('jump',target='changed')
    label('left');emit('branch_variable',integers=[1000,0,0],target='loop')
    cursor(2);emit('set_variable',integers=[1000,0])
    label('changed');emit('service','sound_effect',[0x200000,0,0x70,0x40]);emit('jump',target='begin')
    label('finish');emit('stop',batch=False)
    for i,target in patches:code[i]['target']=labels[target]
    return dict(format='radiata.native-script.v1',translation='source-reviewed native card-choice substate, not a full card manager',
                inputs=dict(initial_choice='variable 1000, 0/1',buttons='right 0x20, left 0x80, confirm 0x4000'),
                outputs=dict(choice='variable 1000',completion='stopped'),
                source_evidence=['0x384f74..0x384fc4','0x385080..0x385268'],
                instructions=code,host_services=['sound_effect'])
