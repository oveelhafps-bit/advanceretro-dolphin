import sys,struct
b=open(sys.argv[1],'rb').read(); b+=b'\0'*(-len(b)%32)
h=bytearray(256); struct.pack_into('>I',h,0,256); struct.pack_into('>I',h,0x48,0x80004000); struct.pack_into('>I',h,0x90,len(b)); struct.pack_into('>I',h,0xE0,0x80004000)
open(sys.argv[2],'wb').write(bytes(h)+b)
