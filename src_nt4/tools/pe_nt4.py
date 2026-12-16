import struct,sys
p=sys.argv[1]; b=bytearray(open(p,'rb').read())
pe=struct.unpack_from('<I',b,0x3c)[0]; oh=pe+24
struct.pack_into('<HH',b,oh+40,4,0)   # OS version
struct.pack_into('<HH',b,oh+48,4,0)   # subsystem version
co=oh+64; struct.pack_into('<I',b,co,0)
s=0
for i in range(0,len(b)//2*2,2):
    s+=struct.unpack_from('<H',b,i)[0]; s=(s&0xffff)+(s>>16)
if len(b)&1: s+=b[-1]; s=(s&0xffff)+(s>>16)
s=(s&0xffff)+(s>>16); s+=len(b)
struct.pack_into('<I',b,co,s); open(p,'wb').write(b); print(p,'checksum',hex(s))
