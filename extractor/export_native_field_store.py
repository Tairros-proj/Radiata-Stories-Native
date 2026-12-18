"""Export initial bag, authored shop list and prices for field transactions."""
import json,struct
from field_event_reader import TASK,ROOT,source,commands,raw_page
from inventory_reader import items,letters,name,names,sales
from native_scene_assets import require
from export_native_field_talk import rows as script, merchant_branch

# Fixed residents have historical cue IDs. Scheduled residents instead
# use the duty selector and the page's own dialogue-bank key.
MERCHANTS=((165,1,0),(166,1,0),(299,2,29902),(304,2,30402))
def merchants():
    for actor,slot,fixed in MERCHANTS:
        role,hello,choice,bye=merchant_branch(script(f'a/{actor}/{slot}/4'))
        base=actor*100 if fixed else 0x200000+actor*64
        cue=fixed or 0x100000+actor*32+role
        yield actor,slot,choice,cue,fixed or base+hello,base+bye

def merchant_rows():
    return [f'RADIATA_FIELD_MERCHANTS_V1 {len(MERCHANTS)}',
            *(f'{cue} {hello} {bye}' for _,_,_,cue,hello,bye in merchants())]

def stock():
    ready={}
    worn={a:set() for a,_,_ in MERCHANTS}
    actor=0
    for offset,op,f,b,w in commands(source('e/800/2/0')):
        if op==0x15 and f==1:actor=w[0]
        if actor!=1 and actor not in worn:continue
        if actor in worn and op==0x1a and f==2:worn[actor].add(w[0]&65535)
        if op==0x19 and f==0:
            item,n=w[0]&65535,w[0]>>16
            require(n>0 and item>0,'Invalid inventory grant')
            ready.setdefault(actor,{})[item]=n
        if op==0x14 and w[:2]==[3872,0x6000000]:
            ready.setdefault(actor,{})[0]=w[2]
    # Equipment and key items are owned by the equipment and story systems,
    # never placed in this merchant's sellable list.
    bag={id:n for id,n in ready[1].items() if not id or items[28*id+20]>>4==7}
    require(bag=={0:100,823:2,832:1,866:1,867:1},'Changed initial bag')
    goods=list(ready[299])
    require(goods==[823,832,833,834,838,866],'Changed seller list')
    return bag, {cue:[i for i in ready[a] if i and i not in worn[a]]
                 for a,_,_,cue,_,_ in merchants()}

def options(actor,page,slot=2):
    program=[(op,w) for _,op,f,b,w in commands(source(f'a/{actor}/{slot}/4'))]
    require((0x89,[page]) in program and (0x1b,[0x70007,34,1]) in program and (0x1b,[0x70007,37,1]) in program,
            'Unexpected supply shop program')
    # Choice control 0x240f embeds a zero-terminated glyph stream per option.
    packet=raw_page(source(f'a/{actor}/{slot}/1'),page)
    at=packet.index(b'\x0f\x24')+6
    labels=[]
    for _ in range(3):
        text=''
        while True:
            w,=struct.unpack_from('<H',packet,at);at+=2
            if not w:break
            require(16<=w<len(letters)+16,'Unknown menu glyph')
            text+=letters[w-16]
        labels.append(text)
    require(labels==['Buy','Sell','Quit'],'Changed merchant options')
    return labels

def store_rows(glyphs):
    require(len(items)==1024*28 and len(names)==1024*42,'Invalid item table size')
    bag,goods=stock()
    labels=options(299,17)
    for actor,slot,choice,*_ in merchants():
        require(options(actor,choice,slot)==labels,'Changed shop actions')
    tradeable={161,586,748}.union(*goods.values())
    catalog={}
    for i in range(1,1024):
        if items[i*28+20]>>4!=7 and i not in tradeable:continue
        buy,sell=sales(i)
        label=name(i).rstrip()
        if label and sell and all(ord(c) in glyphs for c in label):
            catalog[i]=(buy,sell,label)
    require((set(bag).union(*goods.values())-{0}).issubset(catalog),'Missing item data')
    rows=[f'RADIATA_FIELD_STORE_V2 {len(bag)} {len(catalog)} {len(goods)}',' '.join(json.dumps(x) for x in labels)]
    rows+= [f'{i} {n}' for i,n in sorted(bag.items())]
    rows+= [f'{i} {buy} {sell} '+json.dumps(label,ensure_ascii=False) for i,(buy,sell,label) in catalog.items()]
    for cue,stock_ids in goods.items():
        rows.append(' '.join(map(str,[cue,len(stock_ids),*stock_ids])))
    return rows
