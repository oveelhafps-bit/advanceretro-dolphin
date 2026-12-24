// Programa de teste do AdvanceRetro para Dreamcast (livre, feito aqui, sem nada da SEGA nem de kits prontos: fala direto com o
// console). Desenha pela placa 3D, toca uma nota (441 Hz enquanto o A está apertado) e grava no memory card (VMU) com START.
// Os números que o teste confere pelo "peek" ficam em "estado":
//   0 marca  1 quadros  2 botões do 1  3 alavanca x  4 alavanca y  5 memory card (1 gravou agora, 2 achou o de antes)
//   6 gatilho L  7 gatilho R  8..10 botões do 2, 3 e 4 (0xFFFFFFFF: sem controle)  11 quantos controles
typedef unsigned u32; typedef unsigned short u16; typedef unsigned char u8;
volatile u32 estado[32] __attribute__((aligned(32), used, section(".estado")));
#define R(a) (*(volatile u32*)(a))
#define PVR(o) R(0xA05F8000 + (o))
#define FISICO(p) ((u32)(p) & 0x1FFFFFFF)
#define SEM_CACHE(p) ((volatile u32*)(FISICO(p) | 0xA0000000))

// ponto flutuante a partir de inteiro, sem usar a unidade de ponto flutuante
static u32 f(int v) { u32 s = 0, e = 158, m; if (!v) return 0; if (v < 0) { s = 0x80000000u; v = -v; } m = v; while (!(m & 0x80000000u)) { m <<= 1; e--; } return s | e << 23 | (m << 1) >> 9; }

// ---- placa de vídeo. Na memória dela: duas imagens, os parâmetros do desenho, as listas por quadradinho e o mapa dos quadradinhos
#define IMAGEM0 0x000000
#define IMAGEM1 0x0A0000
#define PARAM   0x200000
#define FUNDO   0x280000 // o "plano de fundo", contado a partir de PARAM
#define LISTAS  0x300000
#define MAPA    0x340000
#define VRAM32(o) R(0xA5000000 + (o))
static u32 fila = 0;
static void manda(const u32* p) { // 32 bytes para o desenhista, pela "store queue"
  volatile u32* q = (volatile u32*)(0xE0000000 + fila); fila ^= 32; for (int i = 0; i < 8; i++) q[i] = p[i];
  __asm__ volatile("pref @%0" : : "r"(q));
}
static void espera(u32 bit) { for (u32 n = 0; !(R(0xA05F6900) & bit) && n < 4000000; n++); R(0xA05F6900) = bit; }
static void video(void) {
  PVR(0x008) = 0; PVR(0x044) = 0x00800005; PVR(0x05C) = 1 << 20 | 479 << 10 | 319;
  PVR(0x0CC) = 0x104 << 16 | 0x15; PVR(0x0D0) = 0x100; PVR(0x0D4) = 0x7E << 16 | 0x345; PVR(0x0D8) = 524 << 16 | 857; PVR(0x0DC) = 0x24 << 16 | 0x204; PVR(0x0E0) = 0x03F1933F;
  PVR(0x0E8) = 0x00160000; PVR(0x0EC) = 0xA8; PVR(0x0F0) = 0x28 << 16 | 0x28; PVR(0x040) = 0;
  PVR(0x030) = 0x101; PVR(0x048) = 1; PVR(0x04C) = 160; PVR(0x068) = 639 << 16; PVR(0x06C) = 479 << 16; PVR(0x074) = 1; PVR(0x078) = f(1); PVR(0x07C) = 0x27DF77; PVR(0x080) = 7; PVR(0x084) = 0;
  PVR(0x088) = 0x38D1B717; PVR(0x08C) = 0x01000000 | (FUNDO - PARAM) << 1; PVR(0x098) = 0x402000; PVR(0x0F4) = 0x400; PVR(0x020) = PARAM; PVR(0x02C) = MAPA;
  // o fundo: azul-escuro
  static const u32 plano[] = {0x90800000, 0x20800440, 0}; u32 o = FUNDO; for (int i = 0; i < 3; i++, o += 4) VRAM32(o) = plano[i];
  for (int i = 0; i < 3; i++) { VRAM32(o) = f(i == 2 ? 640 : 0); VRAM32(o + 4) = f(i ? 0 : 480); VRAM32(o + 8) = 0x38D1B717; VRAM32(o + 12) = 0xFF0B2565; o += 16; }
  // só a lista dos desenhos opacos
  o = MAPA; for (u32 y = 0; y < 15; y++) for (u32 x = 0; x < 20; x++) { VRAM32(o) = (y == 14 && x == 19 ? 0x80000000u : 0) | y << 8 | x << 2; VRAM32(o + 4) = LISTAS + (y * 20 + x) * 32; for (int i = 2; i < 6; i++) VRAM32(o + i * 4) = 0x80000000u; o += 24; }
}
static void comeca(void) {
  PVR(0x124) = LISTAS; PVR(0x12C) = LISTAS + 0x20000; PVR(0x128) = PARAM; PVR(0x130) = FUNDO; PVR(0x13C) = 14 << 16 | 19; PVR(0x140) = 1; PVR(0x164) = LISTAS + 300 * 32; PVR(0x144) = 0x80000000u; (void)PVR(0x144);
  static const u32 cabeca[8] = {0x80840000, 0xE0000000, 0x20800000, 0, 0, 0, 0, 0}; manda(cabeca);
}
static void quad(int x, int y, int w, int h, u32 cor) {
  for (int i = 0; i < 4; i++) { u32 v[8] = {i == 3 ? 0xF0000000u : 0xE0000000u, f(i & 2 ? x + w : x), f(i & 1 ? y : y + h), 0x3F800000, 0, 0, cor, 0}; manda(v); }
}
static void termina(void) {
  static const u32 fim[8]; static u32 qual = 0; manda(fim); espera(1 << 7);
  u32 imagem = qual ? IMAGEM1 : IMAGEM0; PVR(0x060) = imagem; PVR(0x064) = imagem; PVR(0x014) = 0xFFFFFFFF; espera(1 << 2);
  while (PVR(0x10C) & 0x2000); while (!(PVR(0x10C) & 0x2000)); PVR(0x050) = imagem; PVR(0x054) = imagem + 1280; qual ^= 1;
}

// ---- controles e memory card, pelo barramento "maple"
static u32 pede[256] __attribute__((aligned(32))), chega[4][256] __attribute__((aligned(32)));
static void maple(void) { R(0xA05F6C80) = 0xC3500000; R(0xA05F6C8C) = 0x6155407F; R(0xA05F6C10) = 0; R(0xA05F6C14) = 1; R(0xA05F6C04) = FISICO(pede); R(0xA05F6C18) = 1; for (u32 n = 0; (R(0xA05F6C18) & 1) && n < 8000000; n++); }
static void controles(void) {
  volatile u32* p = SEM_CACHE(pede);
  for (u32 j = 0; j < 4; j++) { SEM_CACHE(chega[j])[0] = 0xFFFFFFFF; *p++ = (j == 3 ? 0x80000000u : 0) | j << 16 | 1; *p++ = FISICO(chega[j]); *p++ = 9 | (j << 6 | 0x20) << 8 | j << 6 << 16 | 1 << 24; *p++ = 0x01000000; }
  maple(); u32 n = 0;
  for (u32 j = 0; j < 4; j++) { volatile u32* c = SEM_CACHE(chega[j]); u32 b = (c[0] & 0xFF) == 8 ? ~c[2] & 0xFFFF : 0xFFFFFFFF; if (b != 0xFFFFFFFF) n++;
    if (j) estado[7 + j] = b; else { estado[2] = b == 0xFFFFFFFF ? 0 : b; estado[7] = c[2] >> 16 & 0xFF; estado[6] = c[2] >> 24; estado[3] = c[3] & 0xFF; estado[4] = c[3] >> 8 & 0xFF; } }
  estado[11] = n;
}
#define BLOCO (5u << 24) // um bloco livre no meio do cartão
static u32 cartao(int grava) {
  volatile u32 *p = SEM_CACHE(pede), *c = SEM_CACHE(chega[0]);
  if (grava) for (u32 fase = 0; fase <= 4; fase++) {
    u32 dados = fase < 4 ? 32 : 0; c[0] = 0xFFFFFFFF; p[0] = 0x80000000u | (2 + dados); p[1] = FISICO(chega[0]); p[2] = (fase < 4 ? 12 : 13) | 1 << 8 | (2 + dados) << 24; p[3] = 0x02000000; p[4] = BLOCO | fase << 8;
    for (u32 i = 0; i < dados; i++) p[5 + i] = 0x41525445 + fase * 32 + i; maple(); if ((c[0] & 0xFF) != 7) return 0x100 | (c[0] & 0xFF);
  }
  c[0] = 0xFFFFFFFF; p[0] = 0x80000000u | 2; p[1] = FISICO(chega[0]); p[2] = 11 | 1 << 8 | 2 << 24; p[3] = 0x02000000; p[4] = BLOCO; maple();
  if ((c[0] & 0xFF) != 8) return 0; for (u32 i = 0; i < 128; i++) if (c[3 + i] != 0x41525445 + i) return 0; return grava ? 1 : 2;
}

// ---- som: uma onda quadrada em laço no canal 0
#define SOM(o) R(0xA0700000 + (o))
static void fifo(void) { for (u32 n = 0; (R(0xA05F688C) & 0x11) && n < 100000; n++); }
static void som(void) {
  for (u32 i = 0; i < 50; i++) { fifo(); R(0xA0810000 + i * 4) = i < 25 ? 0x18001800 : 0xE800E800; } fifo(); SOM(0x2800) = 0xF;
  static const u16 regs[] = {0x0201, 0x0000, 0, 100, 0x001F, 0x001F, 0, 0, 0, 0x0F00, 0x0024, 0x1FFF, 0x1FFF, 0x1FFF, 0x1FFF, 0x1FFF, 0, 0}; for (u32 i = 0; i < 18; i++) { fifo(); SOM(i * 4) = regs[i]; }
}
static void nota(int toca) { static int antes = 0; if (toca == antes) return; antes = toca; fifo(); SOM(0) = 0x8201 | (toca ? 0x4000 : 0); }

void principal(void) {
  for (int i = 0; i < 32; i++) estado[i] = 0;
  R(0xFF000038) = 0x10; R(0xFF00003C) = 0x10; video(); som(); estado[5] = cartao(0); estado[0] = 0x41525445; u32 n = 0, antes = 0;
  // C B A Start Cima Baixo Esq Dir - Y X
  static const u8 BOT[] = {6, 4, 5, 7, 3, 10, 9, 2, 1};
  for (;;) {
    controles(); estado[1] = ++n; u32 b = estado[2]; nota(!!(b & 4)); if ((b & 8) && !(antes & 8)) estado[5] = cartao(1); antes = b;
    comeca(); quad(0, 0, 640, 480, 0xFF0B2565);
    for (int i = 0; i < 9; i++) quad(32 + i * 48, 50, 36, 36, b >> BOT[i] & 1 ? 0xFFE03C3C : 0xFF44506C);
    quad(480, 86 - (int)(estado[6] >> 3), 36, 4 + (int)(estado[6] >> 3), 0xFFE0A03C); quad(528, 86 - (int)(estado[7] >> 3), 36, 4 + (int)(estado[7] >> 3), 0xFFE0A03C);
    quad(240, 150, 160, 160, 0xFF000000); quad(240 + (int)(estado[3] * 146 >> 8), 150 + (int)(estado[4] * 146 >> 8), 14, 14, 0xFFFFFFFF);
    for (u32 j = 1; j < 4; j++) if (estado[7 + j] != 0xFFFFFFFF) quad(40, 150 + (int)j * 40, 100, 28, estado[7 + j] & 0xFFFF ? 0xFFE03C3C : 0xFF44506C);
    quad(16 + (int)((n * 3) & 511), 440, 30, 14, 0xFFFFFFFF); termina();
  }
}
