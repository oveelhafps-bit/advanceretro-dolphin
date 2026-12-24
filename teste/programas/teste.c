// Programa de teste do AdvanceRetro para PSP (livre, feito aqui, sem nada da Sony). Desenha pela placa de vídeo do console, toca
// uma nota (440 Hz enquanto o X está apertado) e grava um arquivo no cartão com START.
// Os números que o teste confere pelo "peek" ficam em "estado".
#include <pspkernel.h>
#include <pspaudio.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <math.h>
#include <string.h>
PSP_MODULE_INFO("TesteAdvanceRetro", PSP_MODULE_USER, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);
volatile unsigned estado[64] __attribute__((aligned(64), used));
static unsigned lista[65536] __attribute__((aligned(64)));
static volatile int toca = 0;
typedef struct { unsigned cor; short x, y, z, nada; } Ponto;
static void quad(int x, int y, int w, int h, unsigned cor) { // cor em ABGR
  Ponto* p = sceGuGetMemory(2 * sizeof *p); p[0] = (Ponto){cor, x, y, 0, 0}; p[1] = (Ponto){cor, x + w, y + h, 0, 0};
  sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, p);
}
static int som(SceSize n, void* p) {
  static short b[1024 * 2] __attribute__((aligned(64))); int canal = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, 1024, PSP_AUDIO_FORMAT_STEREO), t = 0;
  for (;;) { for (int i = 0; i < 1024; i++, t++) b[i * 2] = b[i * 2 + 1] = toca ? (short)(9000 * sinf(2 * (float)M_PI * 440 * (t % 44100) / 44100)) : 0; sceAudioOutputPannedBlocking(canal, 0x8000, 0x8000, b); estado[20]++; }
  return 0;
}
static unsigned cartao(int grava) { // 1 = gravou agora; 2 = achou o que gravou antes
  const char* arq = "ms0:/PSP/SAVEDATA/ARTE00001/teste.bin"; char t[8] = {0};
  if (grava) { sceIoMkdir("ms0:/PSP/SAVEDATA", 0777); sceIoMkdir("ms0:/PSP/SAVEDATA/ARTE00001", 0777); SceUID f = sceIoOpen(arq, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777); if (f < 0) return f; sceIoWrite(f, "gravado", 8); sceIoClose(f); return 1; }
  SceUID f = sceIoOpen(arq, PSP_O_RDONLY, 0); if (f < 0) return 0; sceIoRead(f, t, 8); sceIoClose(f); return !strcmp(t, "gravado") ? 2 : 0;
}
int main(void) {
  sceGuInit(); sceGuStart(GU_DIRECT, lista); sceGuDrawBuffer(GU_PSM_8888, (void*)0, 512); sceGuDispBuffer(480, 272, (void*)0x88000, 512); sceGuDepthBuffer((void*)0x110000, 512);
  sceGuOffset(2048 - 240, 2048 - 136); sceGuViewport(2048, 2048, 480, 272); sceGuScissor(0, 0, 480, 272); sceGuEnable(GU_SCISSOR_TEST); sceGuDisable(GU_DEPTH_TEST); sceGuDisable(GU_TEXTURE_2D); sceGuShadeModel(GU_FLAT);
  sceGuFinish(); sceGuSync(0, 0); sceDisplayWaitVblankStart(); sceGuDisplay(GU_TRUE);
  sceCtrlSetSamplingCycle(0); sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
  sceKernelStartThread(sceKernelCreateThread("som", som, 0x12, 0x10000, PSP_THREAD_ATTR_USER, 0), 0, 0);
  estado[0] = 0x41525445; estado[5] = cartao(0); unsigned n = 0, antes = 0; SceCtrlData c;
  static const int BOT[] = {PSP_CTRL_LTRIGGER, PSP_CTRL_LEFT, PSP_CTRL_UP, PSP_CTRL_DOWN, PSP_CTRL_RIGHT, PSP_CTRL_SELECT, PSP_CTRL_START, PSP_CTRL_SQUARE, PSP_CTRL_TRIANGLE, PSP_CTRL_CROSS, PSP_CTRL_CIRCLE, PSP_CTRL_RTRIGGER};
  for (;;) {
    sceCtrlReadBufferPositive(&c, 1); estado[1] = ++n; estado[2] = c.Buttons & 0xffff; estado[3] = c.Lx; estado[4] = c.Ly; toca = !!(c.Buttons & PSP_CTRL_CROSS);
    if ((c.Buttons & PSP_CTRL_START) && !(antes & PSP_CTRL_START)) estado[5] = cartao(1); antes = c.Buttons;
    if ((c.Buttons & (PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER | PSP_CTRL_SELECT)) == (PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER | PSP_CTRL_SELECT)) sceKernelExitGame();
    sceGuStart(GU_DIRECT, lista); sceGuClearColor(0xff65250b); sceGuClear(GU_COLOR_BUFFER_BIT);
    for (int i = 0; i < 12; i++) quad(24 + i * 36, 30, 28, 28, (c.Buttons & BOT[i]) ? 0xff3c3ce0 : 0xff6c5044);
    quad(180, 100, 120, 120, 0xff000000); quad(180 + c.Lx * 110 / 255, 100 + c.Ly * 110 / 255, 10, 10, 0xffffffff); quad(10 + (n * 3) % 440, 250, 20, 10, 0xffffffff);
    sceGuFinish(); sceGuSync(0, 0); sceDisplayWaitVblankStart(); sceGuSwapBuffers();
  }
}
