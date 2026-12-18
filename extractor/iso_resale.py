"""All retail sell prices, independent of the active merchant's buying list."""
import struct
from iso_source import Disc
from radiata_archive import unpack_asset

TARGET = 'Config/field-resale.txt'


def recipes():
    return {TARGET}


def rows(disc):
    items = unpack_asset(disc.resource(23))
    if len(items) != 1024 * 28:
        raise ValueError("Wrong product catalog")
    for i in range(1,1024):
        cost,price,flags = struct.unpack_from('<III',items,i*28+12)
        if price and flags & 0x10000:
            if price>99999999 or cost>99999999:
                raise ValueError("Unsupported retail price")
            yield i,price


def generate(iso,output,scratch,wanted):
    if not wanted:
        return
    if wanted != recipes():
        raise ValueError("Unknown resale output")
    products = [f'{i} {v}' for i,v in rows(Disc(iso))]
    path = output / TARGET
    path.parent.mkdir(parents=True,exist_ok=True)
    with path.open('xb') as stream:
        stream.write(('\n'.join([f'RADIATA_RESALE_V1 {len(products)}',*products])+'\n').encode('ascii'))
