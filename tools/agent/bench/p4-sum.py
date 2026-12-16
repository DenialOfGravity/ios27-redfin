# p4-sum.py NAME: the newest $PF/logs/traces/NAME-*/summary.json, key fields
import json,sys,glob,os
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from pf_env import get_pf
d=sorted(glob.glob(os.path.join(get_pf(),'logs','traces','%s-*'%sys.argv[1],'summary.json')),key=os.path.getmtime)[-1]
s=json.load(open(d)); print(d)
for k in ('frames','swipe_fps','interval_vsyncs_swipe','late_intervals_swipe','interval_ms','onscreen_interval_vsyncs','onscreen_interval_ms','gpu_ms_swipe','chain','warning'):
  print(k, json.dumps(s.get(k))[:300])
