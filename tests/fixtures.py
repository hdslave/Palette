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
# Takes that change over at different keys, a drum of its own, and a sample with a crest at both ends.
(dir/'Turns.sfz').write_text("""<group> seq_length=2 loop_mode=one_shot pitch_keytrack=0
<region> seq_position=1 lokey=60 hikey=64 sample=Pure.wav pan=-100
<region> seq_position=2 lokey=59 hikey=62 sample=Pure.wav pan=100
<region> seq_position=2 lokey=63 hikey=65 sample=Pure.wav pan=100
<region> seq_position=1 key=36 sample=Pure.wav pan=-100
<region> seq_position=2 key=36 sample=Pure.wav pan=100
""")
wave('Crest.wav',tone(75,147+2646)[147:],bits=16)
(dir/'Crest.sfz').write_text('<region> sample=Crest.wav loop_mode=no_loop')
(dir/'Edge.sfz').write_text('<region> sample=Tiny.wav loop_mode=loop_sustain loop_start=2 loop_end=4')
(dir/'High.sfz').write_text('<region> sample=Hi.wav loop_mode=loop_continuous')
(dir/'Float.sfz').write_text('<region> sample=Float.wav loop_mode=no_loop')
(dir/'Missing.sfz').write_text('<region> sample=missing file.wav')
(dir/'Loop.sfz').write_text('<region> sample=Tiny.wav loop_mode=loop_continuous loop_start=6 loop_end=2')
(dir/'Escape.sfz').write_text('<region> sample=../../outside.wav')
(dir/'../../outside.wav').write_bytes((dir/'Pure.wav').read_bytes())
# Two sides in 16 bits, with no octaves prepared for higher keys, and a recording without a single frame.
wave('Both.wav',tone(440),tone(660),16);(dir/'Both.sfz').write_text('<region> sample=Both.wav lokey=60 hikey=67 loop_mode=loop_continuous loop_start=0 loop_end=4409')
wave('Empty.wav',[])
(dir/'Bad.sfz').write_text('<region> sample=Tiny.wav ampeg_release=nan')
# What real libraries hold beside the notes: none of it may cost the region that plays.
(dir/'Plain.sfz').write_text('<region> sample=Pure.wav loop_mode=loop_continuous loop_start=0 loop_end=4409')
(dir/'Mixed.sfz').write_text("""/* a kit
 with a header */
#define $KEY 60
#define $KEYS 61 // two words, then a comment
<control> note_offset=0 set_cc20=5
<global> loop_mode=loop_continuous loop_start=0 loop_end=4409 pitch_keycenter=$KEY
<region> sample=Pure.wav hicc64=63 locc20=5 $$ stray
<region> sample=Pure.wav locc64=64
<region> sample=Pure.wav trigger=release
<region> sample=Pure.wav key=-1 on_locc64=126 on_hicc64=127
<region> sample=Pure.wav end=-1
<region> sample=*silence key=$KEYS
<region> sample=missing.wav
<region> sample=Empty.wav
<region> sample=Pure.wav key=$KEYS volume=99 ampeg_release=long loop_start=9000 loop_end=9100
""")
(dir/'Switch.sfz').write_text("""<global> sw_lokey=24 sw_hikey=25 sw_default=25 lokey=40
<region> sample=Pure.wav sw_last=24
<region> sample=Pure.wav sw_last=25 transpose=12
""")
(dir/'Chance.sfz').write_text('<region> sample=Pure.wav hirand=0.5\n<region> sample=Pure.wav lorand=0.5 transpose=12')
(dir/'Shift.sfz').write_text('<control> octave_offset=1\n<region> sample=Pure.wav key=C4')
(dir/'Mac.sfz').write_bytes(b'// B\xf6sendorfer\r<region>\rsample=Pure.wav loop_mode=loop_continuous\rloop_start=0 loop_end=4409')
(dir/'Dull.sfz').write_text('<region> sample=Pure.wav loop_mode=loop_continuous loop_start=0 loop_end=4409 cutoff=110')
(dir/'Sweep.sfz').write_text('<region> sample=Pure.wav loop_mode=loop_continuous loop_start=0 loop_end=4409 cutoff=110 '
    'resonance=3 fileg_depth=6000 fileg_decay=0.5 fileg_sustain=0 fileg_release=0.2 pitchlfo_freq=5 pitchlfo_depth=100 amplfo_freq=3 amplfo_depth=3')
# Notes that die away behind a filter that stays where it is, as most programs of a SoundFont do.
(dir/'Decay.sfz').write_text('<region> sample=Pure.wav loop_mode=loop_continuous loop_start=0 loop_end=4409 cutoff=3000 '
    'ampeg_decay=4 ampeg_sustain=5 ampeg_release=2')
# A kit whose files name their samples by places on the computer it was made on, with the folders that came along.
# A sample that only shares its name with one further out is not in the kit.
(dir/'Kit/Keys').mkdir(parents=True,exist_ok=True);(dir/'Kit/Shots/Piano').mkdir(parents=True,exist_ok=True)
(dir/'Kit/Shots/Piano/A4.wav').write_bytes((dir/'Pure.wav').read_bytes())
once=' loop_mode=loop_continuous loop_start=0 loop_end=4409'
(dir/'Kit/Keys/Moved.sfz').write_text('<region> sample=..\\..\\Volumes\\Disk\\Kits\\Shots\\Piano\\A4.wav'+once)
(dir/'Kit/Keys/Drive.sfz').write_text('<region> sample=C:\\Kits\\Shots\\Piano\\A4.wav'+once)
(dir/'Kit/Keys/Folder.sfz').write_text('<control> default_path=../Shots/Piano\n<region> sample=A4.wav'+once)
(dir/'Kit/Keys/Stray.sfz').write_text('<region> sample=Kits/Pure.wav')
# As many folders as possible have to fit. A folder without its last stroke comes before a name that is close, and
# a file never takes the place of one that it asks for.
(dir/'Kit/Piano').mkdir(exist_ok=True);(dir/'Kit/Keys/Sub/Kick').mkdir(parents=True,exist_ok=True)
for wrong in ('Kit/Piano/A4.wav','Kit/Keys/Kick1.wav'):(dir/wrong).write_bytes((dir/'Tiny.wav').read_bytes())
(dir/'Kit/Keys/Sub/Kick/1.wav').write_bytes((dir/'Pure.wav').read_bytes())
(dir/'Kit/Keys/Stroke.sfz').write_text('<control> default_path=Sub/Kick\n<region> sample=1.wav'+once)
(dir/'Kit/Keys/Self.sfz').write_text('#include "Data/Self.sfz"\n<region> sample=../Shots/Piano/A4.wav'+once)
# A path can go through a folder that did not come along. It still leads to its file, and not to one of the same name.
(dir/'Kit/Gone').mkdir(exist_ok=True);(dir/'Kit/Gone/A4.wav').write_bytes((dir/'Tiny.wav').read_bytes())
for right in ('Kit/A5.wav','Kit/Keys/A4.wav'):(dir/right).write_bytes((dir/'Pure.wav').read_bytes())
(dir/'Kit/Keys/Above.sfz').write_text('<control> default_path=Gone/\n<region> sample=../../A5.wav'+once)
# A path that works comes first, and a folder without its last stroke is still a folder.
(dir/'Kit/Keys/A5.wav').write_bytes((dir/'Tiny.wav').read_bytes())
for name,folder in (('Works','Sub'),('Open','Gone')):
    (dir/f'Kit/Keys/{name}.sfz').write_text(f'<control> default_path={folder}\n<region> sample=../../A5.wav'+once)
(dir/'Kit/Keys/Beside.sfz').write_text('<region> sample=Gone\\..\\.\\A4.wav'+once)
# A loop that does not meet its own start, as it is and with a crossfade over the seam. Then one so short that all
# of it is a crossfade.
wave('Far.wav',tone(440,44100),bits=16)
seam='<region> sample=Far.wav loop_mode=loop_sustain ampeg_release=1 loop_start=1500 loop_end=3830'
(dir/'Seam.sfz').write_text(seam);(dir/'Cross.sfz').write_text(seam+' loop_crossfade=0.02')
for name,start,end in ('Brief',1525,1684),('Short',1530,1929),('Whole',2000,3930):
    (dir/(name+'.sfz')).write_text(f'<region> sample=Far.wav loop_mode=loop_sustain ampeg_release=1 loop_start={start} loop_end={end} loop_crossfade=1')
curve='<region> sample=Pure.wav'+once+' amp_velcurve_64=0.25 amp_velcurve_100=1 amp_velcurve_200=0'
(dir/'Curve.sfz').write_text(curve+' amp_keytrack=-1 amp_keycenter=72');(dir/'Under.sfz').write_text(curve+' amp_veltrack=-100')
# What ends a note that another group cuts off: nothing but a short fade, its own release, or a time of its own.
end='<region> key=61 group=2 sample=Pure.wav volume=-120\n<region> key=60 group=1 off_by=2 sample=Pure.wav loop_start=0 loop_end=4409 '
for name,rest in dict(Fast='',Normal='ampeg_release=0.5 off_mode=normal',Time='ampeg_release=0.05 off_time=0.4 off_mode=time',
                      Soon='ampeg_release=0.05 off_time=0.4',Now='off_time=0 off_mode=time').items():
    (dir/(name+'.sfz')).write_text(end+'loop_mode=loop_continuous '+rest)
# A fine recording that only fits in 16 bits a frame, and one that does not fit at all.
def long(name,data,count,bits):
    head=pack('<HHIIHH',1,1,44100,44100*bits//8,bits//8,bits)
    with open(dir/name,'wb') as f:
        f.write(b'RIFF'+pack('<I',36+count)+b'WAVE'+chunk('fmt ',head)+b'data'+pack('<I',count)+data);f.truncate(44+count)
fine=b''.join(int(x*(1<<23)).to_bytes(3,'little',signed=True) for x in tone(440))*3000
long('Big.wav',fine,len(fine),24);long('Huge.wav',b'',54_000_000,16)
wave('Fine.wav',tone(440));(dir/'Fine.sfz').write_text('<region> sample=Fine.wav')
# A long loop that needs the room of all that was read before it, the way round another loop included.
long('Long.wav',b'',30_000_000,24)
cross='<region> sample=Fine.wav hikey=72 loop_mode=loop_continuous loop_start=1500 loop_end=3830 loop_crossfade=0.02\n'
(dir/'Room.sfz').write_text(cross);(dir/'Tight.sfz').write_text(cross+'<region> sample=Long.wav key=73 loop_mode=loop_continuous loop_start=5000000 loop_end=9399999 loop_crossfade=100')
(dir/'Big.sfz').write_text('<region> sample=Big.wav key=60');(dir/'Huge.sfz').write_text('<region> sample=Huge.wav')
streamed=bytearray((dir/'Pure.wav').read_bytes());streamed[4:8]=b'\xff'*4
(dir/'Streamed.wav').write_bytes(streamed+b'\0\0\0')
(dir/'Streamed.sfz').write_text('<region> sample=Streamed.wav loop_mode=loop_continuous loop_start=0 loop_end=4409')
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
# One program that decays for two seconds of a hundred decibels, down to 20 dB below its start, then lets go as fast.
fade=gen(33,-32768)+gen(34,-32768)+gen(35,-32768)+gen(36,1200)+gen(37,200)+gen(38,1200)+gen(48,100)+gen(54,1)+gen(53,0)
pf=chunk('phdr',header('Fade',0,0)+header('EOP',0,1))+chunk('pbag',bag(0,1))+chunk('pmod',bytes(10))+chunk('pgen',gen(41,0)+gen(0,0))
pf+=chunk('inst',pack('<20sH20sH',b'Fade',0,b'EOI',1))+chunk('ibag',bag(0,9))+chunk('imod',bytes(10))+chunk('igen',fade+gen(0,0))
(dir/'Fade.sf2').write_bytes(bank(pf+chunk('shdr',sample('Soft',0)+bytes(46))))
# A stereo recording the way a SoundFont keeps it: two mono samples in two zones, left and right. In the second
# program one zone has a setting that nobody hears, so that its two stay apart.
side=gen(33,-32768)+gen(34,-32768)+gen(35,-32768)+gen(36,3600)+gen(37,300)+gen(38,-3600)+gen(8,9000)+gen(54,1)
twin=gen(17,-500)+side+gen(53,0)+gen(17,500)+side+gen(53,1)
apart=gen(17,-500)+side+gen(53,0)+gen(17,500)+gen(27,-3600)+side+gen(53,1)
pt=chunk('phdr',header('Twin',0,0)+header('Apart',1,1)+header('EOP',0,2))+chunk('pbag',bag(0,1,2))+chunk('pmod',bytes(10))
pt+=chunk('pgen',gen(41,0)+gen(41,1)+gen(0,0))+chunk('inst',pack('<20sH20sH20sH',b'Twin',0,b'Apart',2,b'EOI',4))
pt+=chunk('ibag',bag(0,10,20,30,41))+chunk('imod',bytes(10))+chunk('igen',twin+apart+gen(0,0))
(dir/'Twin.sf2').write_bytes(bank(pt+chunk('shdr',sample('Left',0)+sample('Right',4456)+bytes(46))))
# Two programs on one instrument behind a low filter. Its lines take the velocity off the level and give it to the
# filter, and the second program adds the usual level back. A line on a pedal and one with no known target do nothing.
def mod(source,target,amount,scale=0):
    return pack('<HHhHH',source,target,amount,scale,0)
def pairs(*x):
    return b''.join(pack('<HH',*v) for v in x)
dim=gen(33,-32768)+gen(34,-32768)+gen(35,-32768)+gen(8,4500)+gen(54,1)+gen(53,0)
lines=chunk('imod',mod(0x502,48,0)+mod(2,8,9600)+mod(0xc0,8,9000)+mod(2,99,500)+bytes(10))
pm=chunk('phdr',header('Moves',0,0)+header('Louder',1,1)+header('EOP',0,2))+chunk('pbag',pairs((0,0),(1,0),(2,1)))
pm+=chunk('pmod',mod(0x502,48,960)+bytes(10))+chunk('pgen',gen(41,0)+gen(41,0)+gen(0,0))
pm+=chunk('inst',pack('<20sH20sH',b'Moves',0,b'EOI',1))+chunk('ibag',pairs((0,0),(6,4)))+lines+chunk('igen',dim+gen(0,0))
pm+=chunk('shdr',sample('Soft',0)+bytes(46))
(dir/'Moves.sf2').write_bytes(bank(pm))
# The same with its table cut off in the middle of the second line: the first still counts.
(dir/'Torn.sf2').write_bytes(bank(pm.replace(lines,chunk('imod',lines[8:23]))))
import shutil,subprocess
if shutil.which('flac'):
    subprocess.run(['flac','--silent','--force','--no-padding','--no-seektable','--force-raw-format',
        '--endian=little','--sign=signed','--channels=1','--bps=16','--sample-rate=44100',
        '-o',str(dir/'Sample.flac'),'-'],input=b''.join(pack('<h',int(x*32768)) for x in tone(440)),check=True)
    (dir/'Compressed.sfz').write_text('<region> sample=Sample.flac loop_mode=loop_continuous')
    # Longer than would fit in floats.
    subprocess.run(['flac','--silent','--force','--no-padding','--no-seektable','--force-raw-format',
        '--endian=little','--sign=signed','--channels=1','--bps=16','--sample-rate=44100',
        '-o',str(dir/'Long.flac'),'-'],input=bytes(26_000_000),check=True)
    (dir/'Longest.sfz').write_text('<region> sample=Long.flac key=60')
