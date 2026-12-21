"""Replay adapter for the older experiment profile directory."""
from pathlib import Path
import sys
from bridges import install, mesh_asset_hooks


def build(root, out, *, player=False):
    opening = root / 'packaging/switch/experiments/opening'
    path = opening / 'partition-pgo.py'
    source = path.read_text()
    start = source.index('out=trained.parent/')
    end = source.index(';out.mkdir', start)
    retained = out.parent / 'native-material-pgo'
    source = source[:start] + 'out=Path(' + repr(str(retained)) + ')' + source[end:]
    source = source.replace('for u in (2,10,16,28,29)', 'for u in (10,16,28)')
    # The pinned profile and native anchors need the original control flow.
    # Strip the traversal counters after the checks, before final assembly.
    source = source.replace('\n  sp.run(c,cwd=w,check=True)\n',
                            "\n  c.insert(1, '-DRECOMP_WALK=RECOMP_SPIN')\n  sp.run(c,cwd=w,check=True)\n")
    source = source.replace("for f in out.glob('recomp_*.s'):f.unlink()", '')
    saved = sys.argv
    try:
        sys.argv = [str(path)]
        exec(compile(source, str(path), 'exec'), {'__file__': str(path)})
    finally:
        sys.argv = saved
    install(root, out, retained, out.parent / 'opening-partition-pgo', player=player)
