// Programa de teste do AdvanceRetro para GameCube e Wii (livre, feito aqui, sem nada da Nintendo). Desenha pela placa de vídeo do
// console, toca uma nota (440 Hz enquanto o A está apertado) e grava um arquivo no memory card (GameCube) com START.
// Os números que o teste confere pelo "peek" ficam em "estado".
#include <gccore.h>
#include <asndlib.h>
#include <malloc.h>
#include <math.h>
#include <string.h>
#ifdef HW_RVL
#include <wiiuse/wpad.h>
#endif
volatile u32 estado[64] __attribute__((aligned(32)));
static void quad(int x, int y, int w, int h, u32 c) {
  GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
  GX_Position2s16(x, y); GX_Color1u32(c); GX_Position2s16(x + w, y); GX_Color1u32(c); GX_Position2s16(x + w, y + h); GX_Color1u32(c); GX_Position2s16(x, y + h); GX_Color1u32(c);
  GX_End();
}
static s16 nota[4800 * 2] __attribute__((aligned(32)));
#ifdef HW_DOL
static u8 area[CARD_WORKAREA_SIZE] __attribute__((aligned(32)));
static u8 bloco[8192] __attribute__((aligned(32)));
static u32 cartao(int grava) { // 1 = gravou; 2 = achou o que gravou antes
  static int pronto = 0; if (!pronto) { CARD_Init("ARTE", "AR"); pronto = 1; }
  s32 r = 0; for (int i = 0; i < 100 && (r = CARD_ProbeEx(CARD_SLOTA, NULL, NULL)) == CARD_ERROR_BUSY; i++) VIDEO_WaitVSync();
  if (r < 0 || (r = CARD_Mount(CARD_SLOTA, area, NULL)) < 0) return 0x80000000 | (u32)-r;
  card_file f; u32 v = 0;
  if (CARD_Open(CARD_SLOTA, "AdvanceRetro", &f) == 0) { if (CARD_Read(&f, bloco, 8192, 0) == 0 && !strcmp((char*)bloco, "gravado")) v = 2; if (!grava) CARD_Close(&f); }
  else if (grava) r = CARD_Create(CARD_SLOTA, "AdvanceRetro", 8192, &f);
  if (grava) { memset(bloco, 0, 8192); strcpy((char*)bloco, "gravado"); r = CARD_Write(&f, bloco, 8192, 0); v = r == 0 ? 1 : 0x80000000 | (u32)-r; CARD_Close(&f); }
  CARD_Unmount(CARD_SLOTA); return v;
}
#endif
int main(void) {
  VIDEO_Init(); PAD_Init();
#ifdef HW_RVL
  WPAD_Init(); WPAD_SetVRes(WPAD_CHAN_ALL, 640, 480);
#endif
  GXRModeObj* m = &TVNtsc480IntDf; void* xfb[2]; for (int i = 0; i < 2; i++) xfb[i] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(m));
  VIDEO_Configure(m); VIDEO_SetNextFramebuffer(xfb[0]); VIDEO_SetBlack(FALSE); VIDEO_Flush(); VIDEO_WaitVSync();
  void* fifo = memalign(32, 256 * 1024); memset(fifo, 0, 256 * 1024); GX_Init(fifo, 256 * 1024);
  GXColor fundo = {11, 37, 101, 255}; GX_SetCopyClear(fundo, 0x00ffffff);
  GX_SetViewport(0, 0, m->fbWidth, m->efbHeight, 0, 1); GX_SetDispCopyYScale(GX_GetYScaleFactor(m->efbHeight, m->xfbHeight)); GX_SetScissor(0, 0, m->fbWidth, m->efbHeight);
  GX_SetDispCopySrc(0, 0, m->fbWidth, m->efbHeight); GX_SetDispCopyDst(m->fbWidth, m->xfbHeight); GX_SetCopyFilter(m->aa, m->sample_pattern, GX_FALSE, m->vfilter); GX_SetFieldMode(m->field_rendering, GX_DISABLE);
  GX_SetCullMode(GX_CULL_NONE); GX_SetNumChans(1); GX_SetNumTexGens(0); GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0); GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
  GX_ClearVtxDesc(); GX_SetVtxDesc(GX_VA_POS, GX_DIRECT); GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT); GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XY, GX_S16, 0); GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
  Mtx44 p; guOrtho(p, 0, 480, 0, 640, 0, 1); GX_LoadProjectionMtx(p, GX_ORTHOGRAPHIC); Mtx v; guMtxIdentity(v); GX_LoadPosMtxImm(v, GX_PNMTX0); GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
  ASND_Init(); ASND_Pause(0); for (int i = 0; i < 4800; i++) nota[i * 2] = nota[i * 2 + 1] = (s16)(9000 * sinf(2 * M_PI * 440 * i / 48000)); DCFlushRange(nota, sizeof nota); int toca = 0;
  u32 n = 0, f = 0; estado[0] = 0x41525445;
#ifdef HW_DOL
  estado[62] = cartao(0);
#endif
  for (;;) {
    u32 ligados = PAD_ScanPads(), a = 0; estado[1] = ++n; estado[10] = ligados;
    for (int c = 0; c < 4; c++) {
      estado[2 + c] = (PAD_ButtonsHeld(c) << 16) | (u8)PAD_StickX(c) << 8 | (u8)PAD_StickY(c); estado[6 + c] = (u32)(u8)PAD_SubStickX(c) << 24 | (u32)(u8)PAD_SubStickY(c) << 16 | PAD_TriggerL(c) << 8 | PAD_TriggerR(c);
      a |= PAD_ButtonsHeld(c) & PAD_BUTTON_A;
    }
#ifdef HW_DOL
    if (PAD_ButtonsDown(0) & PAD_BUTTON_START) estado[62] = cartao(1);
    for (int c = 0; c < 4; c++) { // uma linha por jogador ligado, com os botões e a alavanca
      if (!((ligados >> c) & 1)) continue; int y = 50 + c * 100, b = PAD_ButtonsHeld(c);
      for (int i = 0; i < 13; i++) quad(40 + i * 30, y, 24, 24, (b >> i) & 1 ? 0xE03C3CFF : 0x44506CFF);
      quad(480, y - 20, 90, 90, 0x000000FF); quad(521 + PAD_StickX(c) * 38 / 128, y + 21 - PAD_StickY(c) * 38 / 128, 8, 8, 0xFFFFFFFF);
    }
#else
    if (n == 240) WPAD_SetDataFormat(WPAD_CHAN_ALL, WPAD_FMT_BTNS_ACC_IR); // depois de o Nunchuk se apresentar: junto com a câmera, a libogc se perde
    WPAD_ScanPads();
    for (int c = 0; c < 2; c++) {
      WPADData* d = WPAD_Data(c); volatile u32* e = &estado[12 + c * 12]; u32 tipo = 0; int ok = WPAD_Probe(c, &tipo) == WPAD_ERR_NONE;
      e[0] = ok; e[1] = ok ? d->btns_h : 0; e[2] = ok ? d->ir.valid : 0; e[3] = (u32)(s32)d->ir.x; e[4] = (u32)(s32)d->ir.y; e[5] = ok ? (d->exp.type ? d->exp.type : tipo) : 0; e[11] = ok ? tipo << 16 | d->exp.type << 8 | (d->data_present & 0xff) : 0; e[6] = 0;
      if (ok && d->exp.type == WPAD_EXP_NUNCHUK) e[6] = d->exp.nunchuk.js.pos.x << 8 | d->exp.nunchuk.js.pos.y;
      if (ok && d->exp.type == WPAD_EXP_CLASSIC) e[6] = d->exp.classic.btns;
      e[7] = (u32)(s32)(d->gforce.x * 100); e[8] = (u32)(s32)(d->gforce.y * 100); e[9] = (u32)(s32)(d->gforce.z * 100);
      for (int i = 0; ok && i < 16; i++) quad(40 + i * 32, 40 + c * 60, 26, 26, (e[1] >> i) & 1 ? 0xE03C3CFF : 0x44506CFF);
      if (e[2]) quad((int)d->ir.x - 9, (int)d->ir.y - 9, 18, 18, c ? 0x40D060FF : 0xFFFFFFFF);
      a |= e[1] & WPAD_BUTTON_A;
    }
#endif
    if (a && !toca) { ASND_SetInfiniteVoice(0, VOICE_STEREO_16BIT, 48000, 0, nota, sizeof nota, 200, 200); toca = 1; } else if (!a && toca) { ASND_StopVoice(0); toca = 0; }
    quad(20 + (n * 4) % 580, 455, 20, 14, 0xFFFFFFFF);
    GX_DrawDone(); f ^= 1; GX_CopyDisp(xfb[f], GX_TRUE); GX_Flush(); VIDEO_SetNextFramebuffer(xfb[f]); VIDEO_Flush(); VIDEO_WaitVSync();
  }
}
