// Programa de teste do AdvanceRetro para o Wii (livre): mostra o que chega do controle do Wii e deixa os números em "estado"
#include <gccore.h>
#include <wiiuse/wpad.h>
#include <stdlib.h>
volatile u32 estado[64] __attribute__((aligned(32)));
static u32* xfb;
static void rect(int x,int y,int w,int h,u32 c){ if(x<0)x=0; if(y<0)y=0; for(int j=y;j<y+h&&j<480;j++) for(int i=x/2;i<(x+w)/2&&i<320;i++) xfb[j*320+i]=c; }
int main(void){
  VIDEO_Init(); WPAD_Init(); PAD_Init();
  GXRModeObj* m=&TVNtsc480IntDf; xfb=MEM_K0_TO_K1(SYS_AllocateFramebuffer(m));
  VIDEO_Configure(m); VIDEO_SetNextFramebuffer(xfb); VIDEO_SetBlack(FALSE); VIDEO_Flush(); VIDEO_WaitVSync();
  WPAD_SetDataFormat(WPAD_CHAN_ALL,WPAD_FMT_BTNS_ACC_IR); WPAD_SetVRes(WPAD_CHAN_ALL,640,480);
  u32 n=0; estado[0]=0x41525445;
  for(;;){
    WPAD_ScanPads(); PAD_ScanPads(); estado[1]=++n;
    rect(0,0,640,480,0x30A03070);
    for(int c=0;c<2;c++){
      WPADData* d=WPAD_Data(c); volatile u32* e=&estado[2+c*12]; u32 tipo=0; int r=WPAD_Probe(c,&tipo);
      e[0]=(r==WPAD_ERR_NONE)?1:0; e[1]=r?0:d->btns_h; e[2]=r?0:d->ir.valid; e[3]=(u32)(s32)d->ir.x; e[4]=(u32)(s32)d->ir.y; e[5]=r?0:d->exp.type;
      e[6]=0; if(!r&&d->exp.type==WPAD_EXP_NUNCHUK) e[6]=(d->exp.nunchuk.js.pos.x<<8)|d->exp.nunchuk.js.pos.y;
      if(!r&&d->exp.type==WPAD_EXP_CLASSIC) e[6]=d->exp.classic.btns;
      e[7]=(u32)(s32)(d->gforce.x*100); e[8]=(u32)(s32)(d->gforce.y*100); e[9]=(u32)(s32)(d->gforce.z*100); e[10]=(PAD_ButtonsHeld(c)<<16)|(u8)PAD_StickX(c)<<8|(u8)PAD_StickY(c);
      for(int b=0;b<16;b++) rect(40+b*32,40+c*60,26,26,(e[1]>>b)&1?0xE010E094:0x50805080);
      if(e[2]) rect((int)d->ir.x-8,(int)d->ir.y-8,16,16,c?0x90E09040:0xEB80EB80);
    }
    rect(20+(n*4)%580,455,20,14,0xEB80EB80);
    VIDEO_WaitVSync();
  }
}
