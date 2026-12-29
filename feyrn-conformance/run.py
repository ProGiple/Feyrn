#!/usr/bin/env python3
"""Run small, self-contained Feyrn conformance programs. No project rebuild."""
import argparse
import collections
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
FY = ROOT / 'build-feyrn/fy'
WORK = HERE / 'work'
OUT = HERE / 'results'
BASE = ['--no-color', '--diag=compact']
BANNER = re.compile(r'╭─+╮\n│[^\n]*FEYRN COMPILER & VM[^\n]*\n(?:[^\n]*\n)*?╰─+╯[^\n]*(?:\n|$)')

def text(b):
    return b.decode('utf-8', 'backslashreplace')


def run_one(test):
    source, cfg, mode = test
    name = source.stem
    result = dict(case=name, mode=mode, ref=cfg.get('ref', ''), calls=[])
    with tempfile.TemporaryDirectory(prefix=name+'-', dir=WORK) as tmp:
        wd = Path(tmp) / 'local/test/project/src/unit'
        wd.mkdir(parents=True)
        env = dict(os.environ, HOME=tmp, TMPDIR=tmp, TMP=tmp, TEMP=tmp, XDG_CACHE_HOME=tmp,
                   FEYRN_REPO_DIR=tmp, FEYRN_STDLIB_DIR=str(ROOT / 'stdlib'), TZ='UTC')
        (wd/'props.fy').write_text(cfg.get('props', 'props LocalTest {}')+'\n')
        (wd/'Probe.fy').write_bytes(source.read_bytes())
        for extra in source.parent.glob(name+'.*.fy'):
            (wd/extra.name.split('.',1)[1]).write_bytes(extra.read_bytes())

        def call(*args, exe=FY):
            record = {'argv':[exe.name, *args]}
            result['calls'].append(record)
            try:
                p = subprocess.run([exe, *args], cwd=wd, env=env, stdin=subprocess.DEVNULL,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
            except subprocess.TimeoutExpired:
                record.update(rc='timeout', stdout='', stderr='timeout')
                return record
            record.update(rc=p.returncode, stdout=text(p.stdout), stderr=text(p.stderr))
            return record

        def run(*opts):
            return call('run','Probe.fy', *BASE, *opts)

        def stop(reason):
            result.update(status='ERROR', actual=reason)
            return result

        def compare(expected, actual, ok=True):
            verdict = 'PASS' if ok and actual == expected else ('DIFF' if cfg.get('probe') else 'FAIL')
            result.update(status=verdict, expected=expected, actual=actual)
            return result

        args = cfg.get('args', [])
        if mode == 'check':
            rec = call('check', *cfg.get('files', ['Probe.fy']), *BASE, '-q')
            err = rec['stderr']+rec['stdout']
            if rec['rc'] not in (0,1): return stop('check failed to run')
            if 'warning' in cfg:
                match=any(re.search(cfg['warning'],line,re.I) for line in err.splitlines() if 'warning[' in line and 'Probe.fy:' in line)
                return compare(cfg['warning'],cfg['warning'] if rec['rc']==0 and match else err)
            pattern = cfg.get('error')
            if pattern:
                errors = [line for line in err.splitlines() if 'error[' in line]
                ok = rec['rc']==1 and any(re.search(pattern,line,re.I) for line in errors)
                result.update(expected=pattern, actual='\n'.join(errors) or ('accepted' if rec['rc']==0 else err),
                              status='PASS' if ok else ('DIFF' if cfg.get('probe') else 'FAIL'))
                return result
            return compare('accepted','accepted' if rec['rc']==0 else err)
        if mode == 'cache-import':
            dependency = wd/'Extra.fy'
            first = run('-q')
            dependency.write_text(dependency.read_text().replace('return 11;', 'return 22;'))
            second = run('-q')
            control = run('--no-cache','-q')
            if any(r['rc'] != 0 for r in (first,second,control)) or control['stdout'] != '22\n':
                return stop('import control did not compile or read updated file')
            return compare(['11\n','22\n','22\n'],[r['stdout'] for r in (first,second,control)])
        if mode == 'cache-mode':
            records = [run('--jit'),run('--jit')]
            if any(r['rc'] != 0 for r in records): return stop('JIT launch failed')
            backend = ['JIT' if '│ ● JIT' in r['stdout'] else 'VM' if '│ ● VM' in r['stdout'] else '?' for r in records]
            return compare(['JIT','JIT'],backend)
        if mode == 'cache-refresh':
            run('-q','--no-cache')
            r = run()
            if r['rc'] != 0: return stop('cache refresh failed')
            return compare('hit','hit' if '│ ● CACHE' in r['stdout'] else 'miss')
        if mode in ('fbc','entry','aot'):
            native = mode=='aot'
            artifact = 'compiled' if native else 'compiled.fbc'
            build_args = ['--entry','Probe::other'] if mode=='entry' else []
            b = call('build','Probe.fy',*BASE,'--aot' if native else '--vm','-o',artifact,*build_args)
            if b['rc']==1 and 'error[E' in b['stderr']:
                return compare(cfg.get('out'), '[build] '+b['stderr'], False)
            if b['rc']!=0 or not (wd/artifact).is_file(): return stop('build failed')
            result['backend']=('llvm-native' if 'llvm-native' in b['stdout'] else 'standalone') if native else 'fbc-vm'
            r = call(*args,exe=wd/artifact) if native else call('run',artifact,*BASE,'-q',*(['--',*args] if args else []))
        else:
            options = ['--jit'] if mode=='jit' else ['--vm','-q']
            r = run('--no-cache',*options,*(['--',*args] if args else []))
            if mode=='jit':
                result['backend']='native-jit' if 'native x86-64' in r['stdout'] else 'vm-fallback' if 'vm-fallback' in r['stdout'] else 'unidentified'
        actual = r['stdout']
        if mode=='jit': actual=BANNER.sub('',actual)
        if cfg.get('runtime_error'):
            err = r['stderr']+'\n'+actual
            # A compile-time refusal is not an execution error.
            runtime = 'error[E4001]' in err or 'JIT runtime trap' in err or mode=='aot' or mode=='fbc'
            valid = r['rc']==1 and runtime and re.search(cfg['runtime_error'],err,re.I)
            result.update(status='PASS' if valid else 'FAIL', expected='runtime: '+cfg['runtime_error'],actual=err if r['rc'] else actual)
            return result
        if r['rc']!=0:
            if r['rc']!=1: return stop('unexpected exit: '+str(r['rc']))
            actual='[exit 1] '+r['stderr']+actual
        return compare(cfg['out'],actual,r['rc']==0)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--match',default='.',help='regex on case names; partial runs leave saved results alone')
    p.add_argument('--jobs',type=int,default=3)
    opts=p.parse_args()
    if not FY.is_file(): p.error('requires build-feyrn/fy in the repository')
    WORK.mkdir(exist_ok=True); OUT.mkdir(exist_ok=True)
    tests=[]
    for file in sorted((HERE/'cases').glob('*.fy')):
        if '.' in file.stem or not re.search(opts.match,file.stem): continue
        header=file.read_text().splitlines()[0]
        if not header.startswith('// test '): p.error(f'missing test metadata: {file.name}')
        cfg=json.loads(header[8:])
        for mode in cfg.get('modes',['vm']): tests.append((file,cfg,mode))
    if not tests: p.error('no matches')
    with concurrent.futures.ThreadPoolExecutor(max_workers=opts.jobs) as pool:
        rows=list(pool.map(run_one,tests))
    counts=collections.Counter(r['status'] for r in rows)
    for r in rows:
        if r['status']!='PASS' or opts.match!='.':
            print(r['case'],r['mode'],r.get('backend',''),r['status'],repr(r['actual'])[:165])
    print(len({r['case'] for r in rows}),'cases;',len(rows),'checks;',dict(counts))
    if opts.match=='.':
        details={'binary':str(FY.relative_to(ROOT)), 'sha256':hashlib.sha256(FY.read_bytes()).hexdigest(),
                 'counts':dict(counts), 'tests':rows}
        (OUT/'runs.json').write_text(json.dumps(details,indent=2,ensure_ascii=False)+'\n')
        lines=['case\tmode\tbackend\tstatus\tref\texpected\tactual']
        for r in rows:
            lines.append('\t'.join([r['case'],r['mode'],r.get('backend',''),r['status'],r['ref'],
                json.dumps(r.get('expected'),ensure_ascii=False),json.dumps(r['actual'],ensure_ascii=False)]))
        (OUT/'results.tsv').write_text('\n'.join(lines)+'\n')
    return 2 if counts['ERROR'] else 1 if counts['FAIL'] else 0

if __name__=='__main__': sys.exit(main())
