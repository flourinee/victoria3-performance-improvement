"""Locate differences without changing the upstream state digest or pass/fail rule."""
import hashlib
import re

SHIP = re.compile(rb'\n[\t ]+end_ships_breakdown="\x16ships!\x15v; [0-9]+\x15!\x15tooltippable_concept '
                  rb'\x15tooltip:dw_1813705710,([A-Za-z0-9+/]{11}=)'
                  rb'(?=,DATA_GAME_CONCEPT_TYPE_NAME_TOOLTIP,GameConceptTypeTooltip )')


def header(data, date):
    # Mirrors only the pinned comparator's existing file header normalization.
    stamp = f'\n\tgame_date={date}\n'.encode('ascii')
    h = data[:4096]
    if stamp not in h.partition(b'\n}\n')[0]+b'\n':
        raise ValueError('Missing checkpoint date')
    h = re.sub(re.escape(stamp) + rb'\treal_date=\d{1,3}\.\d{1,2}\.\d{1,2}\n',
               stamp+b'\treal_date=126.12.19\n', h, count=1)
    h, n = re.subn(rb'^SAV0100[\da-fA-F]{8}(?=[\da-fA-F]{8}\n)', b'SAV0100--------', h)
    h, m = re.subn(rb'\nlocal_date_time=\{\n\tpacked_date_time=\d+\n\}', b'', h)
    if (n, m)!=(1,1):
        raise ValueError('Unrecognized checkpoint header')
    return h


def locations(data):
    lo=data.find(b'\nnaval_battle_manager={\n\tdatabase={\n',4096)
    hi=data.find(b'\nnaval_mission_manager={\n',lo)
    if lo<4096 or hi<=lo:
        raise ValueError('No closed naval battle section')
    return {m.start(1):m[1] for m in SHIP.finditer(data,lo,hi)}


class DeltaAudit:
    """Derive the varying byte locations solely from two unpatched controls."""
    def __init__(self,reference,repeat,date):
        self.date=date
        self.base=reference
        self.h=header(reference,date)
        a,b=locations(reference),locations(repeat)
        if not a or a.keys()!=b.keys() or len(reference)!=len(repeat):
            raise ValueError('Reference layout differs')
        self.positions=[i for i in a if a[i]!=b[i]]
        self.outside=self._rest(reference)
        if not self.inspect(repeat)['outside_equal']:
            raise ValueError('Unpatched runs differ outside the observed tooltip fields')

    def _rest(self,data):
        view=memoryview(data)
        h=hashlib.sha256()
        start=4096
        for pos in self.positions:
            h.update(view[start:pos])
            start=pos+12
        h.update(view[start:])
        return h.digest()

    def inspect(self,other):
        dig=hashlib.sha256(header(other,self.date))
        dig.update(memoryview(other)[4096:])
        result=dict(digest=dig.hexdigest(),observed=len(self.positions),outside_equal=False,changed=0)
        if len(other)!=len(self.base) or header(other,self.date)!=self.h:
            return result
        a,b=memoryview(self.base),memoryview(other)
        current=locations(other)
        for i in self.positions:
            if i not in current:
                return result
            result['changed']+=int(a[i:i+12]!=b[i:i+12])
        result['outside_equal']=self.outside==self._rest(other)
        return result
