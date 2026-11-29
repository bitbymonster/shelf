import re, subprocess, os, sys
P=os.path.expanduser("~/Developer/specnext/z88dk-2.4/libsrc/_DEVELOPMENT/sdcc_peeph.3")
lines=open(P).read().split('\n')
head=lines[:3140]; extra='\n'.join(lines[3140:])
blocks=re.split(r'(?m)^(?=replace)', extra)
pre=blocks[0]; blocks=blocks[1:]
print(len(blocks),'extra rules')
def bad(sub):
    open('t.peep','w').write('\n'.join(head)+'\n'+pre+''.join(sub))
    subprocess.run("z88dk-zsdcc --constseg rodata_compiler --reserve-regs-iy -mz80n --legacy-banking --no-optsdcc-in-asm --c1mode --emit-externs --no-c-code-in-asm --no-peep --peep-file t.peep < rep.i -o t.asm", shell=True, capture_output=True)
    return '0x20' not in open('t.asm').read()  # the "| 32" has vanished
env=os.environ
assert bad(blocks), 'full set not bad'
assert not bad([]), 'empty set bad'
s=blocks
n=2
while len(s)>1:
    chunk=max(1,len(s)//n); found=False
    for i in range(0,len(s),chunk):
        cand=s[:i]+s[i+chunk:]
        if cand and bad(cand): s=cand; n=max(n-1,2); found=True; break
    if not found:
        if chunk==1: break
        n=min(len(s),n*2)
print(len(s),'rules needed'); print(''.join(s))
