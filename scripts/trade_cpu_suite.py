"""Create isolated upstream and single-player trade trials from one pinned tree."""
import argparse
import shutil
from pathlib import Path

import cpu_suite

PIN = '574776dca2eafa6c03f3791417d4f6a7483461b5'
ROOT = Path(__file__).resolve().parents[1]
LAB = ROOT / '.local/trade-v053'
MODULES = ['trade_cpu.hpp','trade_cpu.inc','trade_cpu_test.cpp']


def linker_aliases(tree):
    """UCRT64 GCC 15.2 mangles the four C globals used by upstream naked asm.
    Bind each alias to that same object in both arms. Leave upstream C++ intact.
    """
    path = tree/'build.ps1'
    lines = path.read_text(encoding='utf8').splitlines()
    for i, line in enumerate(lines):
        if not line.strip().startswith('Build-Target '):
            continue
        for file, symbols in [('font_map_ro.cpp',['g_font_map_ro_done_3ab0d02','g_font_map_ro_orig_3ab0cd8']),
                              ('stream_save.cpp',['g_stream_save_done_14735d2','g_stream_save_orig_1473594'])]:
            if 'native/memory/'+file in line:
                lines[i] += ''.join(f" '-Wl,--defsym,{s}=_ZN12_GLOBAL__N_1{len(s)}{s}E'" for s in symbols)
    path.write_text('\n'.join(lines)+'\n',encoding='utf8')


def create(which, alias, revision=PIN):
    tree = LAB/which
    cpu_suite.source(tree, revision)
    if alias:
        linker_aliases(tree)
    if which=='candidate':
        add_experiment(tree)


def add_experiment(tree):
    folder=tree/'native/cpu_trials'
    folder.mkdir(exist_ok=True)
    for name in MODULES:
        shutil.copyfile(ROOT/'native/cpu_trials'/name,folder/name)
    install(tree)


def install(tree):
    # Reuse the original 0xda4650 and 0xdd6260 hooks. Do not detour either twice.
    change=cpu_suite.replace
    cpp=tree/'native/economy/state_trades_fast.cpp'
    tasks=tree/'native/scheduling/tasks.cpp'
    change(cpp, '#include "state_trades_fast.hpp"',
           '#include "state_trades_fast.hpp"\n#include "../cpu_trials/trade_cpu.hpp"\n#include <cstdio>')
    anchor='inline bool can_store(std::uint64_t epoch) noexcept {'
    change(cpp,anchor,'#include "../cpu_trials/trade_cpu.inc"\n\n'+anchor)
    anchor='    if (gate_dd6260(g_scope.usable(mp_flag), mp_flag, ret_rva, state, out, good))'
    change(cpp,anchor,'''    if ((trial::bits & trade_cpu::factor) && !mp_flag && trial::job &&
        (ret_rva == 0xdaae68 || ret_rva == kRetDd6260Site))
        return trial::cost_request(state,out,good);
'''+anchor)
    anchor='    std::int64_t tmp = 0;\n    {\n        P1RestoreGuard guard;'
    change(cpp,anchor,'''    if ((trial::bits & trade_cpu::empty) && !mp_flag && trial::job &&
        trial::try_empty(rec,maps,state,good,is_import,delta,good_id)) return;
'''+anchor)
    anchor='bool prepare(unsigned char* base, bool enable_cache) {'
    change(cpp,anchor,'''bool prepare_trial(unsigned char* base, bool enabled) { return trial::install(base,enabled); }
void report_trial() { trial::report(); }

'''+anchor)
    anchor='namespace v3::state_trades_fast {'
    change(tasks,anchor,anchor+'\nbool prepare_trial(unsigned char*, bool);\nvoid report_trial();')
    anchor='        failed_module = "prepare_state_trades_fast";'
    change(tasks,anchor,anchor+'''
    if (!failed_module && !v3::state_trades_fast::prepare_trial(image,player && record))
        failed_module = "prepare_trade_trial";''')
    anchor='extern "C" __declspec(dllexport) void WINAPI V3TaskStats(unsigned long long* out) {'
    change(tasks,anchor,anchor+'\n    v3::state_trades_fast::report_trial();')
    anchor='Build-Target -shared native/scheduling/tasks.cpp'
    change(tree/'build.ps1',anchor,'''Build-Target native/cpu_trials/trade_cpu_test.cpp -o .local/trade_cpu_test.exe
& .local/trade_cpu_test.exe
if ($LASTEXITCODE) { throw 'Trade CPU checks failed' }
'''+anchor)
    # Launcher for this experiment only. Both arms use the same v0.5.3 runner.
    launcher = tree/'scripts/v3.py'
    anchor = "            env['V3PERF_TEST_TRACE'] = str(trace)"
    change(launcher,anchor,anchor+"""
            if globals().get('TRADE_TRIAL') is not None:
                env['V3PERF_TRADE_CPU'] = str(TRADE_TRIAL)""")


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('arm',choices=['author','candidate'])
    parser.add_argument('--gcc15-aliases',action='store_true')
    args=parser.parse_args()
    create(args.arm,args.gcc15_aliases)
