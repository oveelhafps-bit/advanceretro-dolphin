// Programa de teste do AdvanceRetro para GameCube e Wii (livre, feito para isto): mostra os botões na tela e guarda tudo
// em 0x80003200 para o teste conferir pelo "peek". Sem nada da Nintendo.
typedef unsigned int u32; typedef unsigned short u16; typedef unsigned char u8;
#define R16(a) (*(volatile u16*)(a))
#define R32(a) (*(volatile u32*)(a))
#define VI 0xCC002000
#define SI 0xCC006400
#define OUT ((volatile u32*)0x80003200)
#define XFB 0xC0500000
#define PRETO 0x00800080
static void rect(int x,int y,int w,int h,u32 c){ for(int j=y;j<y+h;j++){ volatile u32*p=(volatile u32*)(XFB+j*1280+x*2); for(int i=0;i<w/2;i++) p[i]=c; } }
static const u16 viregs[]={ // NTSC 480i, os números da documentação aberta (YAGCD)
 0x0F06,0x0001,0x4769,0x01AD,0x02EA,0x5140,0x0003,0x0018,0x0002,0x0019,0x410C,0x410C,0x40ED,0x40ED};
int main(void){
  for(int i=0;i<14;i++) if(i!=1) R16(VI+i*2)=viregs[i];
  R32(VI+0x1C)=0x10000000|(0x500000>>5); R32(VI+0x24)=0x10000000|((0x500000+1280)>>5);
  R16(VI+0x48)=0x2850; R16(VI+0x4A)=0x0100;
  R16(VI+0x02)=0x0001; // liga, entrelaçado, NTSC
  // controles: pergunta sozinho a cada quadro
  for(int c=0;c<4;c++) R32(SI+c*12)=0x00400300;
  R32(SI+0x38)=0x80000000; R32(SI+0x30)=0x00F702F0;
  rect(0,0,640,480,0x30A03070);
  u32 n=0, wait=0;
  OUT[0]=0x41525445; // "ARTE"
  for(;;){
    u16 v=R16(VI+0x2C)&0x7FF; if(v>=200&&v<240){ if(wait) continue; wait=1; } else { wait=0; continue; }
    OUT[1]=++n;
    for(int c=0;c<4;c++){
      u32 h=R32(SI+c*12+4), l=R32(SI+c*12+8);
      OUT[2+c*2]=h; OUT[3+c*2]=l;
      int y=40+c*105;
      for(int b=0;b<13;b++){ if(b==7) continue; rect(40+b*30,y,24,24, (h>>(16+b))&1 ? 0xE010E094 : 0x50805080); }
      rect(40,y+34,300,50,PRETO);
      int sx=(h>>8)&255, sy=h&255; rect(40+((sx*130)>>8)/2*2,y+34+(((255-sy)*42)>>8),8,8, (h>>31)?0x5050505A:0xEB80EB80);
    }
    rect(20+(n*4)%580,455,20,14,0xEB80EB80); rect(20+((n-1)*4)%580,455,4,14,0x30A03070);
  }
}
