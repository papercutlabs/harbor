import sys, os, json, tempfile
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
from native_smoke import Terminal
ROOT=Path(os.environ['HARBOR_PICKER_EVIDENCE']) if os.environ.get('HARBOR_PICKER_EVIDENCE') else None
EXE=Path(os.environ['HARBOR_EXECUTABLE'])
class Picker(Terminal):
    def expect(self,text,timeout=3):
        super().expect('Find a conversation' if text=='Ctrl+/' else text,timeout)
def result(t,path):
    for _ in range(100):
        if path.exists():return json.loads(path.read_text())
        t.pump(.02)
    raise AssertionError('No completed CLI result: '+t.text)
checks=[]
def passed(s):checks.append(s);print('PASS',s,flush=True)
with tempfile.TemporaryDirectory(prefix='duet-cli-proof-') as temp:
    base=Path(temp);config=base/'profile'
    env={'HOME':temp,'XDG_CONFIG_HOME':temp,'HARBOR_DEMO_TOPICS':'1','HARBOR_DEMO_ROUTES':'1','HARBOR_DEMO_ROUTE_CHAT_ID':'-100123450001','DUET_HARBOR_CATALOGUE':str(config/'conversations-v1.tsv')}
    owner=Terminal(cols=90,rows=38,config_dir=config,executable=EXE,extra_env=env)
    try:
        owner.picker('Doug');owner.send('preserved draft xy');owner.send(b'\x1b[D')
        before=owner.text;cursor=(owner.screen.cursor.x,owner.screen.cursor.y)
        for cols in (48,76):
            for action in ('float','1','2','cancel','mouse'):
                out=base/f'{cols}-{action}.json'
                t=Picker(cols=cols,rows=30,config_dir=config,executable=EXE,extra_env={**env,'DUET_HARBOR_NATIVE_PICKER':'1'},args=['--picker','--picker-result',str(out),'--picker-slots','1,2','--picker-preview-lines','2'])
                try:
                    t.expect('Papercut Labs > Doug')
                    assert 'Connecting…' not in t.text
                    t.send('oRg wAlK');t.expect('Papercut Labs > Org Walk')
                    t.wait_for(lambda:'Papercut Labs > Doug' not in t.text,'Filtered picker still lists Doug')
                    assert 'Papercut Labs > Doug' not in t.text
                    if ROOT:(ROOT/f'cli-{cols}.txt').write_text(t.text)
                    if action=='cancel':t.send(b'\x1b')
                    elif action=='mouse':
                        y=next(y for y,line in enumerate(t.screen.display) if 'Papercut Labs > Org Walk' in line)
                        t.send(f'\x1b[<0;8;{y+1}M')
                    else:
                        t.send(b'\r');t.expect('Open floating conversation')
                        t.send(b'\r' if action=='float' else action)
                    value=result(t,out)
                    assert value['action']==('cancel' if action=='cancel' else 'assign' if action in ('1','2') else 'float'),value
                    if action!='cancel':
                        assert value['chatID']=='-100123450001' and value['topicID']==421,value
                        assert value['profileID'].startswith('duet-'),value
                        assert value['title']=='Org Walk',value
                        if action in ('1','2'):assert value['slot']==int(action),value
                    passed(f'{cols} cols: {action} returns exact route after native cleanup')
                finally:t.close()
                owner.pump(.02)
                owner.wait_for(lambda:owner.text==before and (owner.screen.cursor.x,owner.screen.cursor.y)==cursor,'Owner draft/caret moved')
                assert owner.text==before and (owner.screen.cursor.x,owner.screen.cursor.y)==cursor,'Owner draft/caret moved'
        passed('Hosted picker leaves sibling draft and exact caret unchanged')
        # The same existing backend emits the actual sent-message event to the picker.
        recent=Picker(cols=76,rows=30,config_dir=config,executable=EXE,extra_env=env,args=['--picker','--picker-result',str(base/'recent.json')])
        try:
            recent.expect('Papercut Labs > Doug')
            owner.clear_draft();owner.picker('Lead B');owner.send('New activity moves this real row');owner.send(b'\r')
            recent.expect('New activity moves this real row')
            rows=[line for line in recent.screen.display if 'Papercut' in line]
            assert 'Lead B' in rows[0],recent.text
            recent.send('lead b');recent.expect('Papercut Labs > Lead B')
            assert 'Papercut Labs > Doug' not in recent.text
            recent.send(b'\x1b');assert result(recent,base/'recent.json')['action']=='cancel'
            passed('Actual backend message reorders by activity and native name search filters the current row')
        finally:recent.close()
        context=base/'context';context.write_text('pcl.duet.picker.context.v1\nready\t0\nslots\t\n')
        out=base/'context-result.json'
        t=Picker(cols=76,rows=30,config_dir=config,executable=EXE,extra_env=env,args=['--picker','--picker-result',str(out),'--picker-context',str(context)])
        try:
            t.send('Doug');t.send(b'\r');t.expect('Pane assignments unavailable')
            t.send('1');assert not out.exists()
            context.write_text('pcl.duet.picker.context.v1\nready\t1\nslots\t1,2\n')
            t.send('2');assert result(t,out)['slot']==2
            passed('Late workspace readiness enables digit placement; missing revisions cannot assign')
        finally:t.close()
        t=Picker(cols=76,rows=30,config_dir=config,executable=EXE,extra_env=env,args=['--picker'])
        try:
            t.send('Org Walk');t.send(b'\r');t.expect('Open conversation');t.send(b'\r');t.expect('Ownership changes when')
            assert 'Find a conversation' not in t.text
            passed('Direct --picker opens actual conversation in same CLI')
        finally:t.close()
        # PCL-2275: a forum topic Telegram reports closed is left out of the picker file Duet's command palette reads.
        rooms=base/'rooms-profile';snapshot=rooms/'picker.tsv'
        t=Terminal(cols=76,rows=30,config_dir=rooms,executable=EXE,extra_env={**env,'HARBOR_DEMO_SEARCH_ROOMS':'1','DUET_HARBOR_CATALOGUE':str(rooms/'conversations-v1.tsv'),'DUET_HARBOR_PICKER_SNAPSHOT':str(snapshot)})
        try:
            names=lambda:[bytes.fromhex(row.split('\t')[4]).decode() for row in snapshot.read_text().splitlines()[1:]] if snapshot.exists() else []
            t.wait_for(lambda:'PA · SBF > PA · SBF · Engagement Lead' in names(),'No picker file with the search rooms')
            names=names()
            assert names.count('PA · SBF')==2 and names.count('PA')==1,names # the group, and the forum PA · SBF listed as a whole; the forum PA
            for name in ('PA > Prospaq (PA-535)','PA · SBF > PA · SBF · Engagement Lead'):assert name in names,names
            assert not any('SBF (PA-534)' in name for name in names),names
            passed('A closed forum topic is left out of the picker file; open topics, the group and both forums stay')
        finally:t.close()
    finally:
        owner.close();owner.wait_backend_shutdown()
if ROOT:(ROOT/'cli-proof-result.json').write_text(json.dumps({'checks':checks,'executable':str(EXE),'passed':len(checks)},indent=2)+'\n')
