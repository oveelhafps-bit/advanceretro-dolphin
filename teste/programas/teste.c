// Programa livre de teste do 3DS, escrito do zero para conferir o modo integrado do AdvanceRetro (com ajuda de IA). Não usa nada da
// Nintendo. Números das chamadas: documentação pública (3dbrew e libctru).
// O que ele faz: desenha a tela de cima com a placa de vídeo e a de baixo com o processador; toca um som; lê os botões, a caneta e os
// sensores; conta no cartão SD quantas vezes abriu; e, com o Y, pede um texto pelo teclado do console.
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef signed short s16; typedef int s32; typedef unsigned long long u64;

// o testador lê isto pelo canal (comando peek): fica sempre no começo da área de dados
__attribute__((section(".estado"), used)) volatile struct {
    u32 magica, quadros, botoes; s16 cx, cy;         // 00
    s16 sx, sy; u32 zl; u16 tx, ty; u32 tocando;     // 10
    s16 ax, ay, az, n0; u32 aberturas, erro;         // 20
    u32 textos, botao; u32 letras; u32 som;          // 30
    u16 texto[16];                                   // 40
} E = {0x33445241};

static inline u32* tls(void) { u32 r; __asm__("mrc p15, 0, %0, c13, c0, 3" : "=r"(r)); return (u32*)r; }
#define C (tls() + 0x20)
#define ESTATICO (tls() + 0x60)
static s32 pede(u32 h) { register u32 r0 __asm__("r0") = h; __asm__ volatile("svc 0x32" : "+r"(r0) : : "r1", "r2", "r3", "r12", "memory", "cc"); return r0 ? (s32)r0 : (s32)C[1]; }
static u32 memoria(u32 op, u32 tam) { register u32 r0 __asm__("r0") = op, r1 __asm__("r1") = 0, r2 __asm__("r2") = 0, r3 __asm__("r3") = tam, r4 __asm__("r4") = 3; __asm__ volatile("svc 0x01" : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3) : "r"(r4) : "r12", "memory", "cc"); return r0 ? 0 : r1; }
static void dorme(u64 ns) { register u32 r0 __asm__("r0") = (u32)ns, r1 __asm__("r1") = (u32)(ns >> 32); __asm__ volatile("svc 0x0A" : "+r"(r0), "+r"(r1) : : "r2", "r3", "r12", "memory", "cc"); }
static u32 evento(u32 tipo) { register u32 r0 __asm__("r0") = 0, r1 __asm__("r1") = tipo; __asm__ volatile("svc 0x17" : "+r"(r0), "+r"(r1) : : "r2", "r3", "r12", "memory", "cc"); return r1; }
static void limpa(u32 h) { register u32 r0 __asm__("r0") = h; __asm__ volatile("svc 0x19" : "+r"(r0) : : "r1", "r2", "r3", "r12", "memory", "cc"); }
static u32 bloco(void* p, u32 tam) { register u32 r0 __asm__("r0") = 3, r1 __asm__("r1") = (u32)p, r2 __asm__("r2") = tam, r3 __asm__("r3") = 3; __asm__ volatile("svc 0x1E" : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3) : : "r12", "memory", "cc"); return r0 ? 0 : r1; }
static s32 mapeia(u32 h, u32 onde, u32 minha, u32 outra) { register u32 r0 __asm__("r0") = h, r1 __asm__("r1") = onde, r2 __asm__("r2") = minha, r3 __asm__("r3") = outra; __asm__ volatile("svc 0x1F" : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3) : : "r12", "memory", "cc"); return r0; }
static s32 espera(u32 h, u64 ns) { register u32 r0 __asm__("r0") = h, r2 __asm__("r2") = (u32)ns, r3 __asm__("r3") = (u32)(ns >> 32); __asm__ volatile("svc 0x24" : "+r"(r0), "+r"(r2), "+r"(r3) : : "r1", "r12", "memory", "cc"); return r0; }
static u32 porta(const char* nome) { register u32 r0 __asm__("r0") = 0, r1 __asm__("r1") = (u32)nome; __asm__ volatile("svc 0x2D" : "+r"(r0), "+r"(r1) : : "r2", "r3", "r12", "memory", "cc"); return r1; }
void* memset(void* p, int v, unsigned n) { u8* d = p; while (n--) *d++ = (u8)v; return p; }
void* memcpy(void* p, const void* o, unsigned n) { u8* d = p; const u8* s = o; while (n--) *d++ = *s++; return p; }

#define CAB(id, n, t) ((id) << 16 | (n) << 6 | (t))
#define PEQUENO(tam, id) ((tam) << 14 | (id) << 10 | 2)
#define PARTE 0xFFFF8001u
static u32 srv, gsp, hid, irrst, apt, dsp, fs, vblank, gspmem = 0x10002000, hidmem = 0x10000000, irmem = 0x10001000, fio;
static u32 servico(const char* nome) {
    u32* c = C; u32 n = 0; c[1] = c[2] = 0; while (nome[n]) { ((char*)&c[1])[n] = nome[n]; n++; }
    c[0] = CAB(5, 4, 0); c[3] = n; c[4] = 0; return pede(srv) ? 0 : C[3];
}
static void erro(u32 n) { if (!E.erro) E.erro = n; }

// ---- placa de vídeo -------------------------------------------------------------------------------------------------
static u32 *lista, n; static u32 alto, baixo; // imagens na memória comum (a de cima vem da placa)
#define VRAM 0x1F000000u
#define FISICO(v) ((v) >= VRAM && (v) < VRAM + 0x600000 ? (v) - VRAM + 0x18000000 : (v) - 0x14000000 + 0x20000000)
static void poe(u32 reg, u32 v) { lista[n++] = v; lista[n++] = reg | 0xF0000; }
static void poem(u32 reg, u32 mask, u32 v) { lista[n++] = v; lista[n++] = reg | mask << 16; }
static u32 f24(float f) { union { float f; u32 u; } v = {f}; if (!(v.u & 0x7FFFFFFF)) return 0; return (v.u >> 31) << 23 | ((((v.u >> 23) & 0xFF) - 127 + 63) & 0x7F) << 16 | ((v.u >> 7) & 0xFFFF); }
static u32 f31(float f) { union { float f; u32 u; } v = {f}; return (v.u >> 31) << 30 | ((((v.u >> 23) & 0xFF) - 127 + 63) & 0x7F) << 23 | (v.u & 0x7FFFFF); }
static void atributo(float x, float y, float z, float w) { const u32 a = f24(x), b = f24(y), c = f24(z), d = f24(w); poe(0x233, d << 8 | c >> 16); poe(0x234, c << 16 | b >> 8); poe(0x235, b << 24 | a); }
static void vertice(float x, float y, float r, float g, float b) { atributo(x, y, -0.5f, 1); atributo(r, g, b, 1); }
static void comando(u32 id, const u32* p) {
    volatile u32* fila = (volatile u32*)(gspmem + 0x800 + fio * 0x200); u32 cab = fila[0], i = cab & 0xFF, q = (cab >> 8) & 0xFF;
    volatile u32* onde = fila + 8 + ((i + q) % 15) * 8; onde[0] = id; for (u32 k = 0; k < 7; k++) onde[1 + k] = p[k];
    fila[0] = (cab & ~0xFF00u) | (q + 1) << 8; C[0] = CAB(0xC, 0, 0); if (pede(gsp)) erro(20);
}
static void quadro(void) { // espera a tela
    espera(vblank, 100000000); limpa(vblank); volatile u8* f = (volatile u8*)(gspmem + fio * 0x40); f[0] = (u8)((f[0] + f[1]) % 0x34); f[1] = 0;
}
static void desenha(int verde, float gira) {
    const u32 cor = VRAM, prof = VRAM + 0x100000;
    { const u32 p[7] = {cor, 0x101A6EFF, cor + 240 * 400 * 4, 0, 0, 0, 0x0201}; comando(2, p); } // fundo azul-escuro
    n = 0;
    poe(0x111, 1); poe(0x110, 1); poe(0x117, 2); poe(0x116, 3); poe(0x11B, 0); poe(0x11C, FISICO(prof) >> 3); poe(0x11D, FISICO(cor) >> 3); poe(0x11E, 1 << 24 | 399 << 12 | 240); poe(0x06E, 1 << 24 | 399 << 12 | 240);
    poe(0x112, 0xF); poe(0x113, 0xF); poe(0x114, 0); poe(0x115, 0);
    poe(0x040, 0); poe(0x041, f24(120)); poe(0x042, f31(1.0f / 120) << 1); poe(0x043, f24(200)); poe(0x044, f31(1.0f / 200) << 1); poe(0x04D, f24(-1)); poe(0x04E, 0); poe(0x06D, 1);
    poe(0x04F, 2); poe(0x050, 0x03020100); poe(0x051, 0x0B0A0908); for (u32 r = 0x052; r < 0x057; r++) poe(r, 0x1F1F1F1F);
    poe(0x061, 0); poe(0x062, 0); poe(0x064, 0); poe(0x065, 0); poe(0x068, 0); poe(0x080, 0x10000); poe(0x08F, 0);
    static const u16 tev[6] = {0xC0, 0xC8, 0xD0, 0xD8, 0xF0, 0xF8}; for (u32 i = 0; i < 6; i++) { poe(tev[i], i ? 0x000F000F : 0); poe(tev[i] + 1u, 0); poe(tev[i] + 2u, 0); poe(tev[i] + 3u, 0xFFFFFFFF); poe(tev[i] + 4u, 0); }
    poe(0x0E0, 0); poe(0x100, 0x00E40100); poe(0x101, 0x01010000); poe(0x102, 3); poe(0x103, 0); poe(0x104, 0); poe(0x105, 0); poe(0x106, 0); poe(0x107, 0x0F00);
    // programa dos vértices: copia a posição e a cor
    poe(0x229, 0); poe(0x244, 0); poe(0x252, 0); poe(0x254, 0); poe(0x289, 0xA0000000); poe(0x242, 1); poe(0x24A, 1); poe(0x251, 1); poe(0x2B0, 0x7FFF0000); poe(0x2B9, 0xA0000001); poe(0x2BA, 0x7FFF0000); poe(0x2BB, 0x76543210); poe(0x2BC, 0xFEDCBA98); poe(0x2BD, 3);
    poe(0x2CB, 0); poe(0x2CC, 0x13u << 26); poe(0x2CC, 0x13u << 26 | 1 << 21 | 1 << 12); poe(0x2CC, 0x22u << 26); poe(0x2BF, 1); poe(0x2D5, 0); poe(0x2D6, 0x36F);
    poe(0x201, 0); poe(0x202, 0x1FFF0000); poem(0x25E, 1, 1); poem(0x25E, 2, 0); poe(0x25F, 1); poem(0x253, 1, 1); poem(0x245, 1, 0); poe(0x232, 0xF);
    const float r = verde ? 0.1f : 1.0f, g = verde ? 0.9f : 0.5f, b = 0.1f;
    vertice(-0.5f, -0.4f, r, g, b); vertice(0.5f, -0.4f, r, g, b); vertice(0.5f, 0.4f, r, g, b); vertice(-0.5f, -0.4f, r, g, b); vertice(0.5f, 0.4f, r, g, b); vertice(-0.5f, 0.4f, r, g, b);
    vertice(0.7f, gira - 0.1f, 1, 1, 1); vertice(0.9f, gira, 1, 1, 1); vertice(0.7f, gira + 0.1f, 1, 1, 1); // um triângulo que passeia
    poem(0x245, 1, 1); poem(0x253, 1, 0); poe(0x231, 1); poe(0x111, 1); poe(0x110, 1); poe(0x010, 0x12345678); if (n & 2) { lista[n++] = 0; lista[n++] = 0; }
    { const u32 p[7] = {(u32)lista, n * 4, 0, 0, 0, 0, 1}; comando(1, p); }
    { const u32 p[7] = {cor, alto, 400 << 16 | 240, 400 << 16 | 240, 1 << 12, 0, 0}; comando(3, p); }
}
static void mostra(u32 tela, u32 onde) { u32* c = C; c[0] = CAB(5, 8, 0); c[1] = tela; c[2] = 0; c[3] = c[4] = onde; c[5] = 240 * 3; c[6] = tela ? 1 : 1 | 1 << 6; c[7] = 0; c[8] = 0; if (pede(gsp)) erro(21); }
static void descarrega(u32 p, u32 tam) { u32* c = C; c[0] = CAB(8, 2, 2); c[1] = p; c[2] = tam; c[3] = 0; c[4] = PARTE; pede(gsp); }

// ---- som ------------------------------------------------------------------------------------------------------------
static u32 vars[15][2]; static s16* onda;
static void liga_som(void) {
    static u8 nada[0x300]; u32* c;
    if (!(dsp = servico("dsp::DSP"))) return erro(30);
    c = C; c[0] = CAB(0x11, 3, 2); c[1] = sizeof nada; c[2] = 0xFF; c[3] = 0xFF; c[4] = sizeof nada << 4 | 10; c[5] = (u32)nada; pede(dsp);
    const u32 ev = evento(1); c = C; c[0] = CAB(0x15, 2, 2); c[1] = 2; c[2] = 2; c[3] = 0; c[4] = ev; pede(dsp);
    c = C; c[0] = CAB(0x17, 1, 0); c[1] = 0x2000; pede(dsp);
    static u32 zero; c = C; c[0] = CAB(0xD, 2, 2); c[1] = 2; c[2] = 4; c[3] = PEQUENO(4, 1); c[4] = (u32)&zero; if (pede(dsp)) erro(31);
    espera(ev, 500000000);
    static u16 v[16]; for (u32 k = 0; k < 2; k++) { c = C; c[0] = CAB(0x10, 3, 0); c[1] = 2; c[2] = 0; c[3] = k ? 30 : 2; ESTATICO[0] = PEQUENO(32, 0); ESTATICO[1] = (u32)v; if (pede(dsp)) erro(32); }
    for (u32 i = 0; i < 15; i++) for (u32 r = 0; r < 2; r++) { c = C; c[0] = CAB(0xC, 1, 0); c[1] = v[i] | r << 16; pede(dsp); vars[i][r] = C[2]; }
    for (u32 i = 0; i < 32768; i++) onda[i] = (i / 37) & 1 ? 6000 : -6000; // uns 440 por segundo
    descarrega((u32)onda, 65536);
    for (u32 r = 0; r < 2; r++) {
        volatile u8* d = (volatile u8*)vars[4][r]; *(volatile float*)(d + 4) = 1.0f; *(volatile u16*)(d + 0x16) = 1; *(volatile u32*)d = 1 << 16 | 1 << 26; // volume geral, dois lados
        volatile u8* s = (volatile u8*)vars[1][r]; volatile float* ganho = (volatile float*)(s + 4); ganho[0] = ganho[1] = 0.8f; *(volatile float*)(s + 0x34) = 1.0f; s[0x38] = 2;
        const u32 fis = FISICO((u32)onda); volatile u16* h = (volatile u16*)s;
        s[0xA0] = 1; // ligado
        h[0xAC / 2] = (u16)(fis >> 16); h[0xAE / 2] = (u16)fis; h[0xB0 / 2] = 0; h[0xB2 / 2] = 32768; // a metade alta vem primeiro
        h[0xB4 / 2] = 1 | 1 << 2; h[0xBC / 2] = 2; h[0xBE / 2] = 1; // um canal, 16 bits; repete; número 1
        *(volatile u32*)s = 1 | 2 | 1 << 16 | 1 << 17 | 1 << 18 | 1 << 25 | 1 << 30;
        *(volatile u16*)vars[0][r] = (u16)(4 + r);
    }
    c = C; c[0] = CAB(7, 1, 0); c[1] = 0x2000; pede(dsp);
}

// ---- cartão SD ------------------------------------------------------------------------------------------------------
static void conta_aberturas(void) {
    static const char nome[] = "/advanceretro-teste.bin"; static u8 vazio[4]; static u32 vezes; u32* c;
    if (!(fs = servico("fs:USER"))) return erro(40);
    c = C; c[0] = CAB(0x801, 0, 2); c[1] = 0x20; pede(fs);
    c = C; c[0] = CAB(0x803, 8, 4); c[1] = 0; c[2] = 9; c[3] = 1; c[4] = 1; c[5] = 3; c[6] = sizeof nome; c[7] = 7; c[8] = 0; c[9] = PEQUENO(1, 2); c[10] = (u32)vazio; c[11] = PEQUENO(sizeof nome, 0); c[12] = (u32)nome;
    if (pede(fs)) return erro(41);
    const u32 f = C[3]; c = C; c[0] = CAB(0x802, 3, 2); c[1] = c[2] = 0; c[3] = 4; c[4] = 4 << 4 | 12; c[5] = (u32)&vezes; pede(f);
    vezes++; c = C; c[0] = CAB(0x803, 4, 2); c[1] = c[2] = 0; c[3] = 4; c[4] = 0x10001; c[5] = 4 << 4 | 10; c[6] = (u32)&vezes; if (pede(f)) erro(42);
    c = C; c[0] = CAB(0x808, 0, 0); pede(f); E.aberturas = vezes;
}

// ---- teclado do console ----------------------------------------------------------------------------------------------
static __attribute__((aligned(0x1000))) u8 pagina[0x1000]; static __attribute__((aligned(4))) u8 conf[0x400];
static s32 pede_apt(const u32* p, u32 q) { u32* c = C; for (u32 i = 0; i < q; i++) c[i] = p[i]; return pede(apt); }
static void liga_apt(void) { const u32 a[] = {CAB(2, 2, 0), 0x300, 0}, b[] = {CAB(3, 1, 0), 0}; if (pede_apt(a, 3)) erro(50); if (pede_apt(b, 2)) erro(51); }
static int recebe(void) { static __attribute__((aligned(4))) u8 p[0x1000]; const u32 a[] = {CAB(0xD, 2, 0), 0x300, 0x1000}; ESTATICO[0] = PEQUENO(0x1000, 0); ESTATICO[1] = (u32)p; if (pede_apt(a, 3)) return 0; const u32 tam = C[4]; if (tam == sizeof conf) memcpy(conf, p, sizeof conf); return tam == sizeof conf ? 2 : 1; }
static void teclado(void) {
    static u32 mem; static const char dica[] = "Nome do jogador"; if (!mem && !(mem = bloco(pagina, 0x1000))) return erro(52);
    memset(conf, 0, sizeof conf); conf[4] = 1; conf[32] = 8; u16* t = (u16*)(conf + 144); for (u32 i = 0; dica[i]; i++) t[i] = (u16)dica[i];
    conf[283] = 1; *(u32*)(conf + 288) = *(u32*)(conf + 296) = *(u32*)(conf + 300) = 0xFFFFFFFF; *(u32*)(conf + 304) = 0x1000; *(u32*)(conf + 308) = 5;
    while (recebe()) {}
    const u32 a[] = {CAB(0x18, 1, 0), 0x401}, b[] = {CAB(0x1E, 2, 4), 0x401, sizeof conf, 0, mem, PEQUENO(sizeof conf, 0), (u32)conf};
    if (pede_apt(a, 2)) erro(53); if (pede_apt(b, 7)) erro(54);
    while (recebe() != 2) dorme(10000000);
    const u32 tam = *(u16*)(conf + 328), de = *(u32*)(conf + 324); E.letras = tam; for (u32 i = 0; i < 16; i++) E.texto[i] = i < tam ? ((u16*)(pagina + de))[i] : 0;
    E.botao = *(u32*)(conf + 312); E.textos++;
}

static void controles(void) {
    volatile u8* m = (volatile u8*)hidmem; u32 i = *(volatile u32*)(m + 0x10) & 7; volatile u8* p = m + 0x28 + i * 0x10; E.botoes = *(volatile u32*)p; E.cx = *(volatile s16*)(p + 12); E.cy = *(volatile s16*)(p + 14);
    i = *(volatile u32*)(m + 0xB8) & 7; p = m + 0xC8 + i * 8; E.tx = *(volatile u16*)p; E.ty = *(volatile u16*)(p + 2); E.tocando = *(volatile u32*)(p + 4) & 1;
    i = *(volatile u32*)(m + 0x118) & 7; p = m + 0x128 + i * 6; E.ax = *(volatile s16*)p; E.ay = *(volatile s16*)(p + 2); E.az = *(volatile s16*)(p + 4);
    if (irrst) { m = (volatile u8*)irmem; i = *(volatile u32*)(m + 0x10) & 7; p = m + 0x18 + i * 0x10; E.zl = *(volatile u32*)p; E.sx = *(volatile s16*)(p + 12); E.sy = *(volatile s16*)(p + 14); }
}

void principal(void) {
    u32* c; srv = porta("srv:"); c = C; c[0] = CAB(1, 0, 2); c[1] = 0x20; if (pede(srv)) erro(1);
    if (!(gsp = servico("gsp::Gpu"))) erro(2); if (!(hid = servico("hid:USER"))) erro(3); if (!(apt = servico("APT:U"))) erro(4); liga_apt();
    c = C; c[0] = CAB(0x16, 1, 2); c[1] = 0; c[2] = 0; c[3] = PARTE; if (pede(gsp)) erro(5);
    vblank = evento(1); c = C; c[0] = CAB(0x13, 1, 2); c[1] = 1; c[2] = 0; c[3] = vblank; pede(gsp); fio = C[2] & 0xFF; if (mapeia(C[4], gspmem, 3, 0x10000000)) erro(6);
    c = C; c[0] = CAB(0xA, 0, 0); if (pede(hid)) erro(7); if (mapeia(C[3], hidmem, 1, 0x10000000)) erro(8);
    c = C; c[0] = CAB(0x11, 0, 0); pede(hid);
    if ((irrst = servico("ir:rst"))) { c = C; c[0] = CAB(1, 0, 0); pede(irrst); const u32 m = C[3]; c = C; c[0] = CAB(2, 2, 0); c[1] = 10; c[2] = 0; pede(irrst); if (mapeia(m, irmem, 1, 0x10000000)) erro(9); }
    const u32 linear = memoria(0x10003, 0x200000); if (!linear) erro(10); alto = linear; baixo = linear + 0x80000; lista = (u32*)(linear + 0x100000); onda = (s16*)(linear + 0x140000);
    c = C; c[0] = CAB(0xB, 1, 0); c[1] = 0; pede(gsp);
    conta_aberturas(); liga_som(); int antes = 0;
    for (;;) {
        controles(); const int y = (E.botoes >> 11) & 1; if (y && !antes) teclado(); antes = y;
        u8* b = (u8*)baixo; for (u32 x = 0; x < 320; x++) for (u32 l = 0; l < 240; l++) { // de lado: cada coluna sobe a partir de baixo
            const int dx = (int)x - E.tx, dy = 239 - (int)l - E.ty, no = E.tocando && dx > -12 && dx < 12 && dy > -12 && dy < 12; u8* p = b + (x * 240 + l) * 3; p[0] = no ? 255 : 90; p[1] = no ? 255 : (u8)(x >> 3); p[2] = no ? 255 : 16; }
        descarrega(baixo, 320 * 240 * 3);
        desenha(E.botoes & 1, (float)((int)(E.quadros % 240) - 120) / 150); quadro(); mostra(0, alto); mostra(1, baixo);
        if (vars[6][0]) { u32 maior = 0; for (u32 r = 0; r < 2; r++) for (u32 i = 0; i < 64; i++) { const int s = ((volatile s16*)vars[6][r])[i]; if ((u32)(s < 0 ? -s : s) > maior) maior = (u32)(s < 0 ? -s : s); } E.som = maior; }
        E.quadros++;
    }
}
