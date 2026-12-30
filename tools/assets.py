"""Pack the panel and a bank of DC-normalized Blackman-windowed sinc kernels."""
import math
from pathlib import Path

art = Path(__file__).resolve().parent.parent / 'art'
with open('assets.cpp','w') as out:
    out.write('#include <cstdint>\nnamespace palette {\n')
    for file, name, dtype, size, total in [('plate.rgb565','plate','uint16_t',2,780*285),('title.alpha','title','uint8_t',1,348*56)]:
        blob=(art/file).read_bytes()
        assert len(blob)==size*total
        out.write(f'extern const {dtype} {name}[]={{\n')
        for i in range(0,len(blob),size*24):
            out.write(','.join(str(int.from_bytes(blob[k:k+size],"little")) for k in range(i,min(i+size*24,len(blob)),size))+',\n')
        out.write('};\n')
    out.write('alignas(32) extern const float kernels[17][1024][24]={\n')
    for band in range(17):
        # The first bank is cardinal. Narrow the passband on upward shifts.
        cutoff=1.0 if not band else .96/(1+band/16)
        out.write('{\n')
        for phase in range(1024):
            row=[]
            for i in range(24):
                x=i-11-phase/1024
                a=x*math.pi
                w=.42+.5*math.cos(a/12)+.08*math.cos(a/6)
                row.append(w*(math.sin(a*cutoff)/a if a else cutoff))
            out.write('{'+','.join(f'{v/sum(row):.9e}f' for v in row)+'},\n')
        out.write('},\n')
    out.write('};\n}\n')
