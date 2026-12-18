"""Inspect the original menu animation banks without running a field scene."""
import sys,struct
import field_event_reader as field
from field_event_reader import ROOT,INDEX
from radiata_archive import member,members,unpack_asset
from radiata_paf import frames,apply_frame
from export_native_field_audio import WORK

RAW=(field._disc.resource(203) if field._disc else
     (ROOT/'work/native-combat-20261213/hud-sources/file-0203.bin').read_bytes())
DESC=member(INDEX,10)

def bank(i):
    return unpack_asset(member(RAW,i,DESC))
