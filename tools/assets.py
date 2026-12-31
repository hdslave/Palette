"""Pack the panel and a bank of DC-normalized Blackman-windowed sinc kernels."""
import math
import re
from pathlib import Path

here = Path(__file__).resolve().parent.parent
art = here / 'art'
taps, phases, bands = (int(re.search(rf'\b{name} = (\d+)', (here/'src/bank.h').read_text())[1]) for name in ('taps', 'phases', 'bands'))
def kernel(band, phase):
    # The first bank is cardinal. Narrow the passband on upward shifts.
    cutoff=1.0 if not band else .96/(1+band/16)
    row=[]
    for i in range(taps):
        x=i-(taps//2-1)-phase/phases
        a=x*math.pi
        w=.42+.5*math.cos(a*2/taps)+.08*math.cos(a*4/taps) if abs(x)<taps/2 else 0
        row.append(w*(math.sin(a*cutoff)/a if a else cutoff))
    return [v/sum(row) for v in row]
with open('assets.cpp','w') as out:
    out.write('#include <cstdint>\nnamespace palette {\n')
    for file, name, dtype, size, total in [('plate.rgb565','plate','uint16_t',2,780*285),('title.alpha','title','uint8_t',1,348*56)]:
        blob=(art/file).read_bytes()
        assert len(blob)==size*total
        out.write(f'extern const {dtype} {name}[]={{\n')
        for i in range(0,len(blob),size*24):
            out.write(','.join(str(int.from_bytes(blob[k:k+size],"little")) for k in range(i,min(i+size*24,len(blob)),size))+',\n')
        out.write('};\n')
    out.write(f'alignas(32) extern const float kernels[{bands}][{phases+1}][{taps}]={{\n')
    for band in range(bands):
        out.write('{\n')
        row=[kernel(band,phase) for phase in range(-1,phases+2)]
        for a,b,c in zip(row,row[1:],row[2:]):
            # Straight lines from row to row run inside the curve by a twelfth of its bend on average.
            out.write('{'+','.join(f'{y-(x-2*y+z)/12:.9e}f' for x,y,z in zip(a,b,c))+'},\n')
        out.write('},\n')
    out.write('};\n}\n')
