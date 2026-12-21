import sys,struct,zlib,json,mmap
src,out,*types=sys.argv[1:]
f=open(src,'rb'); m=mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ)
res={}
pos=0; n=len(m)
# TES4 header record
typ=m[0:4]; size=struct.unpack_from('<I',m,4)[0]; pos=24+size
while pos<n:
    typ=m[pos:pos+4]; size=struct.unpack_from('<I',m,pos+4)[0]
    assert typ==b'GRUP',typ
    label=m[pos+8:pos+12].decode('latin1'); gtype=struct.unpack_from('<I',m,pos+12)[0]
    if gtype==0 and label in types:
        p=pos+24; end=pos+size
        while p<end:
            rt=m[p:p+4]; rs=struct.unpack_from('<I',m,p+4)[0]
            if rt==b'GRUP': p+=rs; continue
            flags=struct.unpack_from('<I',m,p+8)[0]; fid=struct.unpack_from('<I',m,p+12)[0]
            data=m[p+24:p+24+rs]
            if flags&0x40000:
                try: data=zlib.decompress(data[4:])
                except Exception: data=b''
            q=0; ed=None; full=None
            while q+6<=len(data):
                st=data[q:q+4]; sl=struct.unpack_from('<H',data,q+4)[0]
                if st==b'EDID': ed=data[q+6:q+6+sl].rstrip(b'\0').decode('latin1')
                q+=6+sl
                if ed: break
            if ed: res.setdefault(label,{})[ed]='0x%06X'%fid
            p+=24+rs
    pos+=size
json.dump(res,open(out,'w'),indent=0)
print({k:len(v) for k,v in res.items()})
