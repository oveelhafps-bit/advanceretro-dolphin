// Jogo de teste do PS2, escrito por nós com o PS2SDK (kit livre). Não usa nada da Sony nem de jogo de ninguém.
//
// Diferente da ROM de teste (../ps2-rom-teste.cjs), ele vai num disco e precisa de uma BIOS para abrir: serve para testar
// a BIOS livre que vai no app. Faz o que um jogo comum faz: reinicia o processador de entrada e saída (IOP), carrega os
// módulos do disco, lê os dois controles, toca um som, lê um arquivo grande do disco e salva no memory card.
//
// Na tela: as mesmas barras da ROM de teste, o quadrado que anda e, embaixo, uma luz para cada botão apertado.
// O teste lê a situação direto da memória, em SITUACAO.
//   ✕ soma 1 no valor · □ salva o valor no memory card (arquivo de 256 KB, um pedaço por quadro)
#include <fcntl.h>
#include <kernel.h>
#include <sifrpc.h>
#include <iopcontrol.h>
#include <iopheap.h>
#include <loadfile.h>
#include <libpad.h>
#include <libmc.h>
#include <audsrv.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SITUACAO 0x01f00000
static volatile u32 *const S = (volatile u32 *)SITUACAO;
enum { QUADROS, ETAPA, BOTOES1, ALAVANCAS1, BOTOES2, VALOR, LIDO, SALVANDO, SALVOS, CARTAO, SOM, TOCADO, DISCO, MARCA, INTEIRO, MODULOS = 16 };

// ---- vídeo: 640x224 a 60 Hz, tudo escrito direto no GS, como na ROM de teste
#define REG64(a) (*(volatile u64 *)(a))
#define REG32(a) (*(volatile u32 *)(a))
#define LARG 640
#define ALT 224
#define OX ((2048 - LARG / 2) * 16)
#define OY ((2048 - ALT / 2) * 16)
static u64 pac[512][2] __attribute__((aligned(64)));
static int n;
static void cmd(u64 reg, u64 v) { pac[n][0] = v; pac[n][1] = reg; n++; }
static u64 ponto(int x, int y) { return (u64)(OX + x * 16) | ((u64)(OY + y * 16) << 16); }
static void caixa(int r, int g, int b, int x0, int y0, int x1, int y1) {
    cmd(0x01, (u64)r | ((u64)g << 8) | ((u64)b << 16) | (0x80ull << 24) | (0x3f800000ull << 32));
    cmd(0x05, ponto(x0, y0)); cmd(0x05, ponto(x1, y1));
}
static void envia(void) {
    pac[0][0] = (u64)(n - 1) | (1ull << 15) | (1ull << 60); pac[0][1] = 0xe;
    FlushCache(0);
    REG32(0x1000a020) = n; REG32(0x1000a010) = (u32)pac; REG32(0x1000a000) = 0x101;
    while (REG32(0x1000a000) & 0x100) {}
}
static void liga_video(void) {
    REG64(0x12001000) = 0x200;
    SetGsCrt(0, 2, 1);
    REG64(0x12000000) = 0xffa5;
    REG64(0x12000020) = 0;
    REG64(0x12000070) = 10ull << 9;
    REG64(0x12000080) = 636ull | (25ull << 12) | (3ull << 23) | (2559ull << 32) | (223ull << 44);
    REG64(0x120000e0) = 0;
    REG32(0x1000e000) |= 1;
}
static void desenha(void) {
    static const u8 barras[8][3] = {{255, 255, 255}, {255, 230, 0}, {0, 220, 230}, {0, 210, 60}, {225, 0, 200}, {235, 30, 40}, {30, 60, 235}, {120, 60, 200}};
    int i, x = (S[QUADROS] * 2) & 0x1ff;
    n = 1;
    cmd(0x4c, 10ull << 16); cmd(0x4e, 140ull | (1ull << 32)); cmd(0x18, (u64)OX | ((u64)OY << 32));
    cmd(0x40, (639ull << 16) | (223ull << 48)); cmd(0x1a, 1); cmd(0x46, 1); cmd(0x45, 0); cmd(0x47, 0x30000); cmd(0x49, 0); cmd(0x4a, 0);
    cmd(0x00, 6); caixa(24, 18, 44, 0, 0, LARG, ALT);
    for (i = 0; i < 8; i++) caixa(barras[i][0], barras[i][1], barras[i][2], 40 + i * 70, 120, 100 + i * 70, 200);
    caixa(255, 255, 255, x, 40, x + 40, 80);
    for (i = 0; i < 16; i++) { int on = (S[BOTOES1] >> i) & 1; caixa(on ? 90 : 40, on ? 230 : 34, on ? 120 : 62, 40 + i * 34, 208, 64 + i * 34, 216); }
    if (S[SALVANDO]) caixa(255, 120, 40, 590, 206, 610, 218);
    envia();
}

// ---- controles
static char bufPad[2][256] __attribute__((aligned(64)));
static void le_controle(int porta) {
    static int analogico[2];
    struct padButtonStatus b;
    int e = padGetState(porta, 0);
    if (e == PAD_STATE_DISCONN) { S[porta ? BOTOES2 : BOTOES1] = 0; analogico[porta] = 0; return; }
    if (e != PAD_STATE_STABLE && e != PAD_STATE_FINDCTP1) return; // ainda obedecendo à última ordem
    if (!analogico[porta]) { padSetMainMode(porta, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK); analogico[porta] = 1; return; }
    if (!padRead(porta, 0, &b)) return;
    S[porta ? BOTOES2 : BOTOES1] = 0xffff ^ b.btns;
    if (!porta) S[ALAVANCAS1] = b.ljoy_h | (b.ljoy_v << 8) | (b.rjoy_h << 16) | ((u32)b.rjoy_v << 24);
}

// ---- memory card: /ARTE-TESTE/DADOS com 256 KB, todos calculados a partir do valor (um pedaço perdido aparece na leitura)
#define PEDACO 8192
#define PEDACOS 32
enum { MC_LE = 1, MC_ESCREVE = 2, MC_CRIA = 0x200 }; // no memory card os números são estes, e não os do O_RDONLY e cia.
static u32 dados[PEDACO / 4] __attribute__((aligned(64)));
static int arq = -1, feito;
static int cartao(void) { int c, r = 0; mcSync(0, &c, &r); return r; }
static void enche(u32 valor, int pedaco) { int i; for (i = 0; i < PEDACO / 4; i++) dados[i] = valor * 2654435761u + pedaco * 65537u + i; if (!pedaco) dados[0] = valor; }
static void liga_cartao(void) {
    int tipo = 0, livre = 0, fmt = 0, r, i, p, ok = 1; u32 valor;
    S[LIDO] = 0xffffffff;
    if (mcInit(MC_TYPE_XMC) < 0) { S[CARTAO] = 1; return; }
    mcGetInfo(0, 0, &tipo, &livre, &fmt); r = cartao();
    if (tipo != 2) { S[CARTAO] = 0x100 | (r & 0xff); return; }
    if (!fmt || r == -2) { mcFormat(0, 0); if ((r = cartao()) < 0) { S[CARTAO] = 0x200 | (r & 0xff); return; } mcGetInfo(0, 0, &tipo, &livre, &fmt); cartao(); }
    S[CARTAO] = 0;
    mcOpen(0, 0, "/ARTE-TESTE/DADOS", MC_LE); r = cartao(); if (r < 0) return; // ainda não tem save
    i = r; valor = 0;
    for (p = 0; p < PEDACOS; p++) {
        static u32 lido[PEDACO / 4] __attribute__((aligned(64)));
        mcRead(i, lido, PEDACO); if (cartao() != PEDACO) { ok = 0; break; }
        if (!p) valor = lido[0];
        enche(valor, p); if (memcmp(lido, dados, PEDACO)) { ok = 0; break; }
    }
    mcClose(i); cartao();
    S[LIDO] = valor; S[VALOR] = valor; S[INTEIRO] = ok;
}
static void comeca_a_salvar(void) {
    int r;
    if (S[SALVANDO] || S[CARTAO]) return;
    mcMkDir(0, 0, "/ARTE-TESTE"); cartao();
    mcOpen(0, 0, "/ARTE-TESTE/DADOS", MC_LE | MC_ESCREVE | MC_CRIA); r = cartao();
    if (r < 0) { S[CARTAO] = 0x300 | (r & 0xff); return; }
    arq = r; feito = 0; S[SALVANDO] = 1; S[TOCADO + 4] = S[VALOR];
}
static void salva_um_pedaco(void) {
    int r;
    if (!S[SALVANDO]) return;
    enche(S[TOCADO + 4], feito); mcWrite(arq, dados, PEDACO); r = cartao();
    if (r != PEDACO) S[CARTAO] = 0x400 | (r & 0xff);
    if (++feito < PEDACOS && r == PEDACO) return;
    mcClose(arq); cartao(); S[SALVANDO] = 0; S[SALVOS]++;
}

// ---- som: uma nota de 440 Hz, baixinha, do começo ao fim
static short onda[2 * 48000 / 20] __attribute__((aligned(64)));
static void liga_som(void) {
    struct audsrv_fmt_t f = {48000, 16, 2};
    int i;
    for (i = 0; i < 48000 / 20; i++) onda[i * 2] = onda[i * 2 + 1] = (short)(9000.0f * sinf(2.0f * 3.14159265f * 440.0f * i / 48000.0f));
    S[SOM] = audsrv_init();
    if (!S[SOM]) { audsrv_set_format(&f); audsrv_set_volume(MAX_VOLUME); }
}
static void toca(void) {
    if (S[SOM] || audsrv_available() < (int)sizeof(onda)) return;
    S[TOCADO] += audsrv_play_audio((const char *)onda, sizeof(onda));
}

// ---- disco: lê um arquivo de 1 MB inteiro, como um jogo carregando uma fase, e soma tudo
static void le_disco(void) {
    static u32 b[16384 / 4] __attribute__((aligned(64)));
    u32 soma = 0; int f = open("cdrom0:\\DADOS.BIN;1", O_RDONLY), r, i;
    if (f < 0) { S[DISCO] = 0xffffffff; return; }
    while ((r = read(f, b, sizeof(b))) > 0) for (i = 0; i < r / 4; i++) soma = soma * 31 + b[i];
    close(f); S[DISCO] = soma;
}

int main(void) {
    static const char *mods[] = {"SIO2MAN", "PADMAN", "MCMAN", "MCSERV", "LIBSD", "AUDSRV"};
    u32 antes = 0; unsigned i; char nome[64];
    for (i = 0; i < 64; i++) S[i] = 0;
    S[MARCA] = 0x45545241; S[ETAPA] = 1;
    liga_video();
    desenha();
    SifInitRpc(0);
    while (!SifIopReset("", 0)) {}
    while (!SifIopSync()) {}
    SifInitRpc(0); SifLoadFileInit(); SifInitIopHeap(); S[ETAPA] = 2;
    for (i = 0; i < sizeof(mods) / sizeof(*mods); i++) { snprintf(nome, sizeof(nome), "cdrom0:\\%s.IRX;1", mods[i]); S[MODULOS + i] = SifLoadModule(nome, 0, NULL); printf("[jogo] %s = %d\n", nome, (int)S[MODULOS + i]); }
    S[ETAPA] = 3;
    padInit(0); padPortOpen(0, 0, bufPad[0]); padPortOpen(1, 0, bufPad[1]); S[ETAPA] = 4;
    liga_cartao(); S[ETAPA] = 5; printf("[jogo] cartao %x lido %d inteiro %d\n", (int)S[CARTAO], (int)S[LIDO], (int)S[INTEIRO]);
    liga_som(); S[ETAPA] = 6; printf("[jogo] som %d\n", (int)S[SOM]);
    le_disco(); S[ETAPA] = 7; printf("[jogo] disco %08x\n", (int)S[DISCO]);
    for (;;) {
        u32 novos;
        REG64(0x12001000) = 8;
        while (!(REG64(0x12001000) & 8)) {}
        S[QUADROS]++;
        REG64(0x12000070) = 10ull << 9;
        le_controle(0); le_controle(1);
        novos = S[BOTOES1] & ~antes; antes = S[BOTOES1];
        if (novos & PAD_CROSS) S[VALOR]++;
        if (novos & PAD_SQUARE) comeca_a_salvar();
        salva_um_pedaco();
        toca();
        desenha();
    }
}
