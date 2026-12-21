"""Replace pending IDs without collapsing legitimate repeated messages."""
from native_smoke import Terminal

t=Terminal(extra_env={'HARBOR_DEMO_SEND_ID_REPLACEMENT':'1'})
try:
    t.picker('Studio')
    for count in (1,2):
        t.send('A deliberately repeated message');t.send(b'\r');t.wait_for(lambda:'Sending' not in t.text and t.text.count('A deliberately repeated message')==count,f'Not {count} delivered')
    t.picker('Marina');t.picker('Studio')
    t.wait_for(lambda:t.text.count('A deliberately repeated message')==2,'The repeated messages did not come back')
    print('PASS temporary ID replacement; legitimate repeated sends remain distinct')
finally:t.close()
