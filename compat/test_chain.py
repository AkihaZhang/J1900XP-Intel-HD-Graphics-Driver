from check_xp import chain

def check(table,expected):
    def resolve(lib,sym):
        entry=lib+'!'+sym
        return entry in table,table.get(entry)
    assert chain({'videoprt.sys':{'VideoPortZeroMemory'}},resolve)==expected

t={'videoprt.sys!VideoPortZeroMemory':'NTOSKRNL.RtlZeroMemory'}
check(t,['ntkrnlmp.exe!RtlZeroMemory','ntoskrnl.exe!RtlZeroMemory'])
t['ntoskrnl.exe!RtlZeroMemory']=None
check(t,['ntkrnlmp.exe!RtlZeroMemory'])
t['ntkrnlmp.exe!RtlZeroMemory']=None
check(t,[])
t['ntoskrnl.exe!RtlZeroMemory']='NTOSKRNL.RtlZeroMemory'
try:
    check(t,[])
except ValueError:
    pass
else:
    raise AssertionError('forwarder cycle accepted')
print('PASS: missing forwarded exports, multiprocessor kernel and forwarder cycle')
