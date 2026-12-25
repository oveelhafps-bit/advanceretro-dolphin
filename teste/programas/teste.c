// Programa de teste do AdvanceRetro para Xbox (livre, feito aqui, sem nada da Microsoft nem de kits prontos: ocupa o lugar da BIOS e
// fala direto com o console). Desenha na memória de vídeo, lê os controles pelo USB, grava um setor no disco rígido com START e lê a
// memória de ajustes. Os números que o teste confere pelo "peek" ficam em "estado" (endereço físico 0x00080000):
//   0 marca  1 quadros  2 botões do 1  3 alavanca esquerda x  4 y  5 disco (1 gravou agora, 2 achou o de antes)
//   6 gatilho L  7 gatilho R  8 alavanca direita x  9 y  10 botões do 2  11 quantos controles  12 idioma  13 ajustes de vídeo
//   14 botões do 3  15 botões do 4
// Botões: os bits 0 a 7 são cima, baixo, esquerda, direita, Start, Back, L3 e R3; os 8 a 13 são A, B, X, Y, preto e branco
typedef unsigned u32; typedef unsigned short u16; typedef unsigned char u8; typedef short s16;
#define estado ((volatile u32*)0x00080000)
#define R(a) (*(volatile u32*)(a))
#define R8(a) (*(volatile u8*)(a))
static inline void outb(u16 p, u8 v) { __asm__ volatile("outb %0,%1" : : "a"(v), "Nd"(p)); }
static inline void outw(u16 p, u16 v) { __asm__ volatile("outw %0,%1" : : "a"(v), "Nd"(p)); }
static inline void outl(u16 p, u32 v) { __asm__ volatile("outl %0,%1" : : "a"(v), "Nd"(p)); }
static inline u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u16 inw(u16 p) { u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void pci(u32 onde, u32 v) { outl(0xCF8, onde); outl(0xCFC, v); }

// ---- vídeo: 640x480, 32 bits, com duas imagens
#define NV 0xFD000000u
#define IMG(i) (0x03000000u + (i) * 0x00200000u)
static void crt(u8 r, u8 v) { R8(NV + 0x6013D4) = r; R8(NV + 0x6013D5) = v; }
static void seq(u8 r, u8 v) { R8(NV + 0x0C03C4) = r; R8(NV + 0x0C03C5) = v; }
static void gra(u8 r, u8 v) { R8(NV + 0x0C03CE) = r; R8(NV + 0x0C03CF) = v; }
static void atr(u8 r, u8 v) { R8(NV + 0x6013C0) = r; R8(NV + 0x6013C0) = v; }
static void video(void) {
  pci(0x8000F04C, 1); pci(0x8000F018, 0x00010100); pci(0x8000F020, 0xFDF0FD00); pci(0x8000F024, 0xF7F0F000); pci(0x8000F004, 7);
  pci(0x80010010, 0xFD000000); pci(0x80010014, 0xF0000000); pci(0x80010004, 7);
  R(NV + 0x200) = 0xFFFFFFFF; R8(NV + 0x0C03C2) = 0xE3; (void)R8(NV + 0x6013DA);
  seq(0, 3); seq(1, 1); seq(2, 15); seq(3, 0); seq(4, 0x0E); gra(5, 0x40); gra(6, 5); gra(8, 0xFF);
  for (u8 i = 0; i < 16; i++) atr(i, i); atr(0x10, 0x41); atr(0x11, 0); atr(0x12, 15); atr(0x13, 0); atr(0x14, 0); R8(NV + 0x6013C0) = 0x20;
  crt(0x11, 0); crt(0, 0x5F); crt(1, 79); crt(2, 79); crt(3, 0x80); crt(4, 82); crt(5, 0); crt(6, 0x0B); crt(7, 0x3E); crt(8, 0); crt(9, 0x40); crt(0x0C, 0); crt(0x0D, 0);
  u32 linha = 640 * 4 / 8; crt(0x12, 479 & 0xFF); crt(0x13, (u8)linha); crt(0x14, 0); crt(0x15, 0xDF); crt(0x16, 0); crt(0x17, 0xE3); crt(0x18, 0xFF); crt(0x19, (u8)(linha >> 3 & 0xE0)); crt(0x25, 0); crt(0x28, 3);
  R(NV + 0x600140) = 0;
}
static u32 desenho;
static void quad(int x, int y, int w, int h, u32 cor) { for (int j = y; j < y + h; j++) if (j >= 0 && j < 480) { u32* p = (u32*)IMG(desenho) + j * 640 + x; for (int i = 0; i < w; i++) p[i] = cor; } }
static void termina(void) { R(NV + 0x600800) = IMG(desenho); desenho ^= 1; R(NV + 0x600100) = 1; for (u32 n = 0; !(R(NV + 0x600100) & 1) && n < 40000000; n++); }

// ---- USB (OHCI), só com pedidos de controle: acha os hubs e os controles
typedef struct { volatile u32 cfg, fim, ini, prox; } Ed; typedef struct { volatile u32 cfg, buf, prox, ate; } Td;
static struct { u8 hcca[256]; Ed ed; Td td[4]; u8 pedido[16], dados[256]; } usb __attribute__((aligned(256)));
static u32 hc; static const u32 HCS[2] = {0xFED00000, 0xFED08000};
#define H(o) R(hc + (o))
static void dorme(u32 ms) { u32 a = H(0x3C) & 0xFFFF; while (((H(0x3C) - a) & 0xFFFF) < ms); }
static int pede(u8 end, u8 mps, u8 tipo, u8 req, u16 valor, u16 ind, u16 tam) { // devolve 0 se deu certo
  u8* p = usb.pedido; p[0] = tipo; p[1] = req; p[2] = (u8)valor; p[3] = valor >> 8; p[4] = (u8)ind; p[5] = ind >> 8; p[6] = (u8)tam; p[7] = tam >> 8; int le = tipo >> 7, n = 0; Td* t = usb.td;
  t[n] = (Td){0xF2E00000 & ~0x00180000u, (u32)p, (u32)&t[n + 1], (u32)p + 7}; n++;
  if (tam) { t[n] = (Td){0xF3E40000 & ~0x00180000u, (u32)usb.dados, (u32)&t[n + 1], (u32)usb.dados + tam - 1}; t[n].cfg = 0xF0000000 | 7 << 21 | 3 << 24 | (le ? 2 : 1) << 19 | 1 << 18; n++; }
  t[n] = (Td){0xF0000000 | 7 << 21 | 3 << 24 | (le && tam ? 1 : 2) << 19, 0, (u32)&t[n + 1], 0}; n++; t[n] = (Td){0, 0, 0, 0};
  usb.ed.cfg = end | (u32)mps << 16; usb.ed.fim = (u32)&t[n]; usb.ed.prox = 0; usb.ed.ini = (u32)t; H(0x20) = (u32)&usb.ed; H(0x24) = 0; H(0x04) = H(0x04) | 0x10; H(0x08) = 2;
  u32 a = H(0x3C) & 0xFFFF; while ((usb.ed.ini & ~0xFu) != usb.ed.fim && !(usb.ed.ini & 1) && ((H(0x3C) - a) & 0xFFFF) < 60); int ok = !(usb.ed.ini & 1) && (usb.ed.ini & ~0xFu) == usb.ed.fim;
  usb.ed.cfg |= 1 << 14; H(0x04) = H(0x04) & ~0x10u; dorme(2); usb.ed.cfg = 0; return !ok;
}
typedef struct { u8 vale, hc, hub, portas, pai, porta, mps; } Ap; static Ap ap[24]; // o número é o endereço
static void tira(u8 pai, u8 porta, u8 h) { for (u8 i = 1; i < 24; i++) if (ap[i].vale && ap[i].hc == h && ap[i].pai == pai && ap[i].porta == porta) { ap[i].vale = 0; for (u8 p = 1; p < 9; p++) tira(i, p, h); } }
static int tem(u8 pai, u8 porta, u8 h) { for (u8 i = 1; i < 24; i++) if (ap[i].vale && ap[i].hc == h && ap[i].pai == pai && ap[i].porta == porta) return 1; return 0; }
static void chegou(u8 h, u8 pai, u8 porta) { // um aparelho novo, já reiniciado, no endereço 0
  u8 n = 1; while (n < 24 && ap[n].vale) n++; if (n == 24 || pede(0, 8, 0x80, 6, 0x0100, 0, 8)) return; u8 mps = usb.dados[7], classe = usb.dados[4]; if (pede(0, mps, 0, 5, n, 0, 0)) return; dorme(3);
  if (pede(n, mps, 0, 9, 1, 0, 0)) return; ap[n] = (Ap){1, h, classe == 9, 0, pai, porta, mps};
  if (classe == 9) { if (pede(n, mps, 0xA0, 6, 0x2900, 0, 8)) { ap[n].vale = 0; return; } ap[n].portas = usb.dados[2]; for (u8 p = 1; p <= ap[n].portas; p++) pede(n, mps, 0x23, 3, 8, p, 0); dorme(5); }
}
static void procura(void) {
  for (u8 h = 0; h < 2; h++) {
    hc = HCS[h];
    for (u8 p = 0; p < 4; p++) { u32 r = 0x54 + p * 4u, s = H(r); if (!(s & 1)) { if (tem(0, p + 1, h)) tira(0, p + 1, h); } else if (!tem(0, p + 1, h)) { H(r) = 0x10; dorme(12); H(r) = 0x1F0000; dorme(3); chegou(h, 0, p + 1); } }
    for (u8 i = 1; i < 24; i++) if (ap[i].vale && ap[i].hub && ap[i].hc == h) for (u8 p = 1; p <= ap[i].portas; p++) {
      if (pede(i, ap[i].mps, 0xA3, 0, 0, p, 4)) break; u8 s = usb.dados[0], m = usb.dados[2]; if (m & 1) { pede(i, ap[i].mps, 0x23, 1, 16, p, 0); tira(i, p, h); }
      if (!(s & 1)) { tira(i, p, h); continue; } if (tem(i, p, h)) continue; pede(i, ap[i].mps, 0x23, 3, 4, p, 0); dorme(12); pede(i, ap[i].mps, 0x23, 1, 20, p, 0); chegou(h, i, p);
    }
  }
}
static void controles(void) {
  static const u8 QUAL[5] = {0, 2, 3, 0, 1}; u32 n = 0, b[4] = {0, 0, 0, 0}; // a porta 3 da placa do console é a do jogador 1
  for (u8 i = 1; i < 24; i++) if (ap[i].vale && !ap[i].hub) {
    hc = HCS[ap[i].hc]; u8 pai = ap[i].pai; if (!pai || pede(i, ap[i].mps, 0xA1, 1, 0x0100, 0, 20)) continue; const u8* d = usb.dados; u32 x = d[2]; for (int k = 0; k < 6; k++) x |= (u32)(d[4 + k] > 40) << (8 + k);
    u32 j = QUAL[ap[pai].porta < 5 ? ap[pai].porta : 0]; b[j] = x | 0x80000000u; n++; if (!j) { estado[6] = d[10]; estado[7] = d[11]; for (int k = 0; k < 4; k++) estado[(k < 2 ? 3 : 6) + k] = (u32)(32768 + *(const s16*)(d + 12 + k * 2)) >> 8; }
  }
  estado[2] = b[0] & 0xFFFF; estado[10] = b[1]; estado[14] = b[2]; estado[15] = b[3]; estado[11] = n;
}
static void liga_usb(void) {
  pci(0x80001010, 0xFED00000); pci(0x80001004, 7); pci(0x80001810, 0xFED08000); pci(0x80001804, 7);
  for (u8 h = 0; h < 2; h++) { hc = HCS[h]; H(0x08) = 1; for (u32 i = 0; i < 100000 && (H(0x08) & 1); i++); H(0x18) = (u32)usb.hcca; H(0x34) = 0xA7782EDF; H(0x40) = 0x2A2F; H(0x14) = 0xFFFFFFFF; H(0x04) = 0x80; H(0x50) = 0x10000; dorme(20); }
}

// ---- disco rígido: um setor fora das partições, pelo jeito mais simples (porta a porta)
#define SETOR 1000
static int ide(u8 cmd) { for (u32 n = 0; (inb(0x1F7) & 0x80) && n < 9000000; n++); outb(0x1F6, 0xE0); outb(0x1F2, 1); outb(0x1F3, (u8)SETOR); outb(0x1F4, SETOR >> 8); outb(0x1F5, 0); outb(0x1F7, cmd); u8 s = 0; for (u32 n = 0; n < 9000000; n++) { s = inb(0x1F7); if (!(s & 0x80) && (s & 9)) break; } return (s & 8) && !(s & 1); }
static u32 disco(int grava) {
  if (grava) { if (!ide(0x30)) return 0x100; for (int i = 0; i < 256; i++) outw(0x1F0, (u16)(0x5241 + i)); for (u32 n = 0; (inb(0x1F7) & 0x88) && n < 9000000; n++); outb(0x1F7, 0xE7); for (u32 n = 0; (inb(0x1F7) & 0x80) && n < 9000000; n++); }
  if (!ide(0x20)) return 0x200; int igual = 1; for (int i = 0; i < 256; i++) if (inw(0x1F0) != (u16)(0x5241 + i)) igual = 0; return igual ? (grava ? 1 : 2) : 0;
}
// ---- memória de ajustes (EEPROM), pelo SMBus
static u32 ajuste(u8 onde) { u32 v = 0; for (int i = 3; i >= 0; i--) { outb(0xC000, 0xFF); outb(0xC004, 0xA9); outb(0xC008, (u8)(onde + i)); outb(0xC002, 0x0A); for (u32 n = 0; !(inb(0xC000) & 0x3E) && n < 100000; n++); v = v << 8 | inb(0xC006); } return v; }

__attribute__((noreturn)) void principal(void) {
  extern u8 __bss_ini[], __bss_fim[]; for (u8* p = __bss_ini; p < __bss_fim; p++) *p = 0;
  for (int i = 0; i < 32; i++) estado[i] = 0;
  pci(0x80000914, 0xC001); pci(0x80000918, 0xC201); pci(0x80000904, 1); video(); estado[12] = ajuste(0x90); estado[13] = ajuste(0x94); pci(0x80004804, 5); estado[5] = disco(0); liga_usb(); estado[0] = 0x41525445; u32 n = 0, antes = 0;
  static const u8 BOT[] = {10, 8, 9, 11, 4, 0, 1, 2, 3}; // X A B Y Start Cima Baixo Esq Dir
  for (;;) {
    if (n % 20 == 0) procura();
    controles(); estado[1] = ++n; u32 b = estado[2]; if ((b & 16) && !(antes & 16)) estado[5] = disco(1); antes = b;
    quad(0, 0, 640, 480, 0xFF0B2565);
    for (int i = 0; i < 9; i++) quad(32 + i * 48, 50, 36, 36, b >> BOT[i] & 1 ? 0xFFE03C3C : 0xFF44506C);
    quad(480, 82 - (int)(estado[6] >> 3), 36, 4 + (int)(estado[6] >> 3), 0xFFE0A03C); quad(528, 82 - (int)(estado[7] >> 3), 36, 4 + (int)(estado[7] >> 3), 0xFFE0A03C);
    for (int k = 0; k < 2; k++) { int x = 150 + k * 190; quad(x, 150, 160, 160, 0xFF000000); quad(x + (int)(estado[k ? 8 : 3] * 146 >> 8), 150 + (int)((255 - estado[k ? 9 : 4]) * 146 >> 8), 14, 14, 0xFFFFFFFF); }
    for (u32 j = 1; j < 4; j++) { u32 v = estado[j == 1 ? 10 : 12 + j]; if (v) quad(30, 110 + (int)j * 40, 90, 28, v & 0xFFFF ? 0xFFE03C3C : 0xFF44506C); }
    quad(16 + (int)((n * 3) & 511), 440, 30, 14, 0xFFFFFFFF); termina();
  }
}
