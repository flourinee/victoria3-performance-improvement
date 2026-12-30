"""Read the balanced task 121 crossover using one control per three-arm group."""
import argparse
import json
from pathlib import Path
from statistics import median

import compare
import compare_patches as patches
from dual_acceptance import paired
from v3 import digest

ARMS = {'A': 'stock-loop', 'B': 'census-mask-cpu', 'C': 'census-mask-gpu'}
ORDER = 'ABCCBA' + 'CBAABC'


def compare_times(rows, control, test):
    subset = [r for r in rows if r['arm'] in (control, test)]
    expected = [control if x == 'a' else test for x in 'abbabaab']
    if [r['arm'] for r in subset] != expected:
        raise ValueError('Expected chronological ABBA then BAAB')
    result = paired([r['elapsed_ns'] for r in subset])
    ratios = result['ratios']
    return dict(**result, wins=sum(x > 1 for x in ratios),
                abba=median(ratios[:2]), baab=median(ratios[2:]))


def summarize(rows, arm):
    samples = [r['work'] for r in rows if r['arm'] == arm]
    keys = ('states packs rows values waves wide waits timeouts seen prefix classified selected '
            'rounded repair candidates trimmed zero helpers parallel invalid omitted '
            'pack_ns wait_ns directory_ns driver_ns bytes_in bytes_out dense_in dense_out').split()
    out = {k: sum(p[k] for p in samples) for k in keys}
    out['pack_us_per_batch'] = out['pack_ns'] / (out['packs'] * 1000)
    if any('device_peak' in p for p in samples):
        layouts = {('device_peak' in p, 'saved_in' in p, 'run_count' in p) for p in samples}
        if len(layouts) != 1:
            raise ValueError('Mixed census wire formats')
        if 'run_count' in samples[0]:
            for key in ('read_rows', 'spans', 'type_hits', 'delta_words', 'run_count',
                        'suffix_rows', 'qual_changed'):
                out[key] = sum(p[key] for p in samples)
        out['native_prefix_share'] = out['prefix']/out['seen']
        nonzero = out['rounded'] + out['repair']
        out['qualified_nonzero_share'] = out['rounded']/nonzero if nonzero else None
        if arm == 'C':
            counters = ['sent_states', 'cached', 'patched', 'reused', 'retained', 'skipped_jobs',
                        'growth', 'alloc_failed']
            if 'saved_in' in samples[0]:
                counters += ['saved_in', 'saved_out']
            out.update({k: sum(p[k] for p in samples) for k in counters})
            out['peak_bank_bytes'] = max(p['device_peak'] for p in samples)
            out['input_reuse_share'] = out['reused']/(out['reused'] + out['patched'])
            out['wire_bytes_per_row'] = (out['bytes_in'] + out['bytes_out'])/out['rows']
            out['wire_bytes_saved_by_packing'] = 8*(out.get('saved_in',0) + out.get('saved_out',0))
    if arm == 'C':
        out.update(input_saved=1-out['bytes_in']/out['dense_in'],
                   output_saved=1-out['bytes_out']/out['dense_out'])
    return out


def evaluate(manifest, base, folders):
    if len(folders) != len(ORDER):
        raise ValueError('Supply the 12 distinct runs in chronological order')
    patches.pairing(manifest['main'], manifest['candidate'], manifest['allow'])
    vanilla, errors = compare.inspect_run(base)
    vanilla_meta = json.loads((base/'run.json').read_text(encoding='utf8'))
    if (vanilla_meta['files_verified'] or vanilla_meta['profile'] != 'base'
            or 'adapter_check' not in vanilla_meta or vanilla['days'] != 120
            or patches.window_times(base, vanilla)['intervals']['coalesced']):
        raise ValueError('Require an unpatched 120-day adapter-verified reference')
    reference = compare.conditions(vanilla_meta)
    fixed = mapping = None
    origin = -1
    rows, seen = [], set()
    for arm, folder in zip(ORDER, folders, strict=True):
        meta = json.loads((folder/'run.json').read_text(encoding='utf8'))
        key = digest(folder/'ticks.csv')
        current = int((folder/'clock_ms.txt').read_text(encoding='ascii'))
        if key in seen or current <= origin or 'adapter_check' not in meta:
            raise ValueError('Duplicate measurement, out of order run or missing adapter')
        origin = current
        seen.add(key)
        inputs, stats, current_errors = patches.enabled_run(folder, 'candidate', manifest)
        patches.hotspot_pair('census-stock-mask-cpu' if arm == 'B' else 'census-stock-mask-gpu',
                             ARMS[arm], stats['backend'])
        if (inputs[0] != reference or stats['intervals']['coalesced'] or current_errors != errors
                or any(stats[k] != vanilla[k] for k in
                       ('state_sha256', 'simulation_sha256', 'renderer', 'dlc', 'mounted_dlc',
                        'mods_sha256', 'mods'))):
            raise ValueError('Changed controls, simulation, save, error set or timing')
        device = meta['adapter_check']
        identity = inputs, device['board']['pci'], device['board']['driver'], device['board']['name']
        if fixed is None:
            fixed = identity
        if fixed != identity:
            raise ValueError('Different conditions across arms')
        work = stats.get('upstream_metrics', {})
        if arm == 'C':
            if mapping is None:
                mapping = work['uses_mapping']
            if (mapping != work['uses_mapping'] or work['luid'] != device['render_luid']
                    or not work['dense_in'] or not work['dense_out']):
                raise ValueError('Missing or inconsistent GPU transfer evidence')
        rows.append(dict(arm=arm, elapsed_ns=stats['elapsed_ns'], work=work))
    return dict(timings=[(r['arm'], r['elapsed_ns']) for r in rows],
                cpu=compare_times(rows, 'A', 'B'), gpu=compare_times(rows, 'A', 'C'),
                gpu_vs_cpu=compare_times(rows, 'B', 'C'), mapping=mapping,
                cpu_work=summarize(rows, 'B'), gpu_work=summarize(rows, 'C'))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('manifest', type=Path)
    parser.add_argument('base', type=Path)
    parser.add_argument('runs', type=Path, nargs=12)
    args = parser.parse_args()
    try:
        pins = json.loads(args.manifest.read_text(encoding='utf-8-sig'))
        print(json.dumps(evaluate(pins, args.base, args.runs), indent=2))
    except (KeyError, TypeError, ValueError, OSError) as exc:
        parser.exit(2, f'Incomplete task 121 controls: {exc}\n')
