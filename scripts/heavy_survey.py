"""Count serialized populations, goods and AI objects, not live dispatch widths."""
import argparse
from collections import Counter
import json
import mmap
from pathlib import Path
import re


def records(data, name):
    """Native text and Rakaly indent database rows differently."""
    start = data.find(b'\n' + name + b'={\n')
    if start < 0:
        raise ValueError(f'Missing {name!r}')
    pos = data.find(b'\n\tdatabase={\n', start)
    if pos < 0:
        raise ValueError(f'Missing database for {name!r}')
    pos += len(b'\n\tdatabase={\n')
    indent = b'\t\t' if data[pos:pos+2] == b'\t\t' else b''
    pattern = re.compile(indent + rb'(\d+)=(none|\{|\{ \}|\{\})\n')
    end = b'\n' + indent + b'}\n'
    while True:
        if data[pos:pos+2] == b'\t}':
            return
        if data[pos:pos+1] == b'\n':
            pos += 1
            continue
        match = pattern.match(data, pos)
        if not match:
            raise ValueError(f'Unexpected {name!r} record at {pos}')
        pos = match.end()
        if match[2] == b'none':
            continue
        if match[2] != b'{':
            yield int(match[1]), b'', indent+b'\t'
            continue
        last = data.find(end, pos-1)
        if last < 0:
            raise ValueError(f'Unclosed {name!r} record at {pos}')
        yield int(match[1]), data[pos-1:last+1], indent+b'\t'
        pos = last+len(end)


def direct(body, tab, name):
    prefix = b'\n'+tab+name+b'='
    pos = body.find(prefix)
    if pos < 0:
        return None
    pos += len(prefix)
    return body[pos:body.find(b'\n',pos)].strip(b'"')


def goods(body, tab, name):
    begin = body.find(b'\n'+tab+name+b'={\n')
    if begin < 0:
        return []
    end = body.find(b'\n'+tab+b'}', begin)
    if end < 0:
        raise ValueError('Missing goods container end')
    begin = body.find(b'\n'+tab+b'\tgoods={\n',begin,end)
    if begin < 0:
        return []
    end = body.find(b'\n'+tab+b'\t}',begin,end)
    if end < 0:
        raise ValueError('Missing goods list end')
    return re.findall(b'\n'+tab+rb'\t\t(\d+)=',body[begin:end])


def spread(counts):
    values=sorted(counts)
    return dict(groups=len(values),total=sum(values),max=max(values,default=0),
                p95=values[(95*len(values)-1)//100] if values else 0,
                wide=sum(n>=4096 for n in values))


def capacity(counts, row_limit=512, frame_limit=65536):
    """Necessary input bounds only. Excludes no rows for unobserved runtime gates."""
    values=list(counts)
    too_large=[n for n in values if n>row_limit]
    potential=sum(values)-sum(too_large)
    return dict(oversize_states=len(too_large),oversize_rows=sum(too_large),
                best_rows=min(potential,frame_limit),
                excluded_min=sum(values)-min(potential,frame_limit))


def survey(data):
    states={}
    trades=[]
    for key,body,tab in records(data,b'states'):
        country=direct(body,tab,b'country')
        if key in states:
            raise ValueError('Duplicate state ID')
        states[key]=int(country) if country else None
        trades.append(len(goods(body,tab,b'trade')))
    population=Counter()
    types=Counter()
    for _,body,tab in records(data,b'pops'):
        location=direct(body,tab,b'location')
        if not location or not location.isdigit():
            raise ValueError('Unrecognized population state')
        population[int(location)]+=1
        types[direct(body,tab,b'type')]+=1
    buildings=Counter()
    outputs=[]
    inputs=[]
    for _,body,tab in records(data,b'building_manager'):
        location=direct(body,tab,b'state')
        if not location or not location.isdigit():
            raise ValueError('Unrecognized building state')
        buildings[int(location)]+=1
        inputs.append(len(goods(body,tab,b'input_goods')))
        outputs.append(len(goods(body,tab,b'output_goods')))
    owners=Counter(states.values())
    pop_country=Counter()
    for loc,n in population.items():
        if states.get(loc) is not None:
            pop_country[states[loc]]+=n
    ai=Counter()
    for _,body,tab in records(data,b'ai'):
        if direct(body,tab,b'enabled')==b'yes':
            ai['enabled']+=1
            ai['goals']+=body.count(b'\n'+tab+b'ai_goal={')
    arms=Counter()
    for _,body,tab in records(data,b'military_formation_manager'):
        arms[direct(body,tab,b'country')]+=1
    date=re.search(rb'\n\tgame_date=([0-9.]+)',data[:4096])
    if not date or not states or not population or not buildings:
        raise ValueError('Missing header or database')
    return dict(date=date[1].decode('ascii'), states=len(states),
                states_per_country=spread(n for k,n in owners.items() if k is not None),
                pops=spread(population.values()),capacity=capacity(population.values()),
                types=len(types),pops_per_country=spread(pop_country.values()),
                unresolved_pops=sum(n for k,n in population.items() if k not in states),
                buildings=spread(buildings.values()),input_slots=spread(inputs),output_slots=spread(outputs),
                state_trade_slots=spread(trades), ai=dict(ai),formations=spread(arms.values()),
                markets=sum(1 for _ in records(data,b'market_manager')),
                war_records=sum(1 for _ in records(data,b'war_manager')))


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('text',type=Path,nargs='+')
    for source in parser.parse_args().text:
        with source.open('rb') as f, mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ) as data:
            print(json.dumps(survey(data)),flush=True)
