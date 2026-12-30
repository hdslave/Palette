"""Self-contained SF2 and SFZ fixtures from synthetic mono and stereo test tones."""
from pathlib import Path
from math import sin, pi
from struct import pack
dir=Path("build/stick/Samples")
dir.mkdir(parents=True,exist_ok=True)
def chunk(name,data):
    return name.encode()+pack('<I',len(data))+data+bytes(len(data)%2)
def form(name,data):
    return chunk('LIST',name.encode()+data)
def tone(hz,n=4410):
    return [sin(2*pi*i*hz/44100)*.55 for i in range(n)]
def wave(name,l,r=None,bits=24,rate=44100):
    channels=2 if r else 1
    stride=channels*(bits//8)
    fmt=pack('<HHIIHH',3 if bits==32 else 1,channels,rate,rate*stride,stride,bits)
    def sample(x):
        if bits==32:return pack('<f',x)
        return int(x*(1<<(bits-1))).to_bytes(bits//8,"little",signed=True)
    data=b''.join(sample(x) for frame in zip(l,r) for x in frame) if r else b''.join(map(sample,l))
    (dir/name).write_bytes(chunk('RIFF',b'WAVE'+chunk('fmt ',fmt)+chunk('JUNK',b'Z')+chunk('data',data)))
wave("Stereo one.wav",tone(440),tone(660))
wave("Pure.wav",tone(440),bits=16)
wave("Hi.wav",tone(17000),bits=32)
wave("Tiny.wav",tone(2000,7),bits=16)
wave("Float.wav",tone(440),bits=32,rate=48000)
(dir/'Layer.sfz').write_text("""// note names, include and inherited attributes
#define $base C4
<control> default_path=./
<global> ampeg_release=0.06
<master> pitch_keycenter=$base
<group> loop_mode=loop_continuous loop_start=0 loop_end=4409
<region> hivel=63 sample=Pure.wav
#include "loud.inc"
""")
(dir/'loud.inc').write_text('<region> sample=Stereo one.wav lovel=64 // velocity change\n')
(dir/'Round.sfz').write_text('<group> seq_length=2 key=C4 loop_mode=one_shot\n<region> seq_position=1 sample=Pure.wav pan=-100\n<region> seq_position=2 sample="Stereo one.wav" pan=100')
(dir/'Edge.sfz').write_text('<region> sample=Tiny.wav loop_mode=loop_sustain loop_start=2 loop_end=4')
(dir/'High.sfz').write_text('<region> sample=Hi.wav loop_mode=loop_continuous')
(dir/'Float.sfz').write_text('<region> sample=Float.wav loop_mode=no_loop')
(dir/'Missing.sfz').write_text('<region> sample=missing file.wav')
(dir/'Loop.sfz').write_text('<region> sample=Tiny.wav loop_mode=loop_continuous loop_start=6 loop_end=2')
(dir/'Escape.sfz').write_text('<region> sample=../../outside.wav')
(dir/'Bad.sfz').write_text('<region> sample=Tiny.wav ampeg_release=nan')
(dir/'Cycle.sfz').write_text('#include "Cycle.sfz"')
(dir/'Short.sf2').write_bytes(b'RIFF\x78\x42\x43\x45sfbk')
# Two presets share an instrument with two velocity zones. Global zones at
# both levels exercise generator inheritance. PCM includes an sm24 plane.
def header(name,no,bag):
    return pack('<20sHHHIII',name.encode(),no,0,bag,0,0,0)
def gen(op,val):
    return pack('<HH',op,val&65535)
def bag(*indices):
    return b''.join(gen(i,0) for i in indices)
def sample(name,start):
    return pack('<20sIIIIIBbHH',name.encode(),start,start+4410,start,start+4410,44100,60,0,0,1)
samples=[]
for h in [440,660]:
    samples.extend(int(x*(1<<23)) for x in tone(h));samples.extend([0]*46)
info=chunk('ifil',pack('<HH',2,4))+chunk('isng',b'EMU8000\0')+chunk('INAM',b'Probe\0')
sd=chunk('smpl',b''.join(pack('<h',n>>8) for n in samples))+chunk('sm24',bytes(n&255 for n in samples))
pg=gen(17,-500)+gen(41,0)+gen(17,500)+gen(51,12)+gen(41,0)+gen(0,0)
ig=gen(33,-32768)+gen(34,-32768)+gen(35,-32768)+gen(38,-3600)
ig+=gen(44,0x3f00)+gen(54,1)+gen(53,0)+gen(44,0x7f40)+gen(54,3)+gen(53,1)+gen(0,0)
pd=chunk('phdr',header('Azure',0,0)+header('Sienna',1,2)+header('EOP',0,3))
pd+=chunk('pbag',bag(0,1,2,5))+chunk('pmod',bytes(10))+chunk('pgen',pg)
pd+=chunk('inst',pack('<20sH20sH',b'Keys',0,b'EOI',3))+chunk('ibag',bag(0,4,7,10))
pd+=chunk('imod',bytes(10))+chunk('igen',ig)+chunk('shdr',sample('Soft',0)+sample('Loud',4456)+bytes(46))
def bank(p,s=sd):
    return chunk('RIFF',b'sfbk'+form('INFO',info)+form('sdta',s)+form('pdta',p))
(dir/'Acrylic.sf2').write_bytes(bank(pd))
(dir/'Sixteen.sf2').write_bytes(bank(pd,sd[:sd.index(b'sm24')]))
(dir/'Broken.sf2').write_bytes(bank(pd.replace(bag(0,1,2,5),bag(0,999,2,5))))
(dir/'Range.sf2').write_bytes(bank(pd.replace(sample('Soft',0),sample('Soft',10000))))
import shutil,subprocess
if shutil.which('flac'):
    subprocess.run(['flac','--silent','--force','--no-padding','--no-seektable','--force-raw-format',
        '--endian=little','--sign=signed','--channels=1','--bps=16','--sample-rate=44100',
        '-o',str(dir/'Sample.flac'),'-'],input=b''.join(pack('<h',int(x*32768)) for x in tone(440)),check=True)
    (dir/'Compressed.sfz').write_text('<region> sample=Sample.flac loop_mode=loop_continuous')
