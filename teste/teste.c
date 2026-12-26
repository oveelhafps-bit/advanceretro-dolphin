// "Teste do Xbox 360": programa nosso, livre, para conferir o emulador sem nenhum jogo. Mostra dois quadrados que andam com a alavanca de
// cada jogador, acende os botões apertados e toca uma nota enquanto A (jogador 1) está apertado. RB + Back sai.
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64; typedef short i16; typedef int i32;
u32 MmAllocatePhysicalMemoryEx(u32 marcas, u32 tam, u32 uso, u32 min, u32 max, u32 alinha); u32 MmGetPhysicalAddress(u32); u32 KeDelayExecutionThread(u32 modo, u32 alerta, u64 *tempo);
u32 VdInitializeEngines(u32, void *, void *, void *, void *); void VdSetGraphicsInterruptCallback(void (*)(u32, u32), u32); void VdInitializeRingBuffer(u32 fisico, u32 log2); void VdEnableRingBufferRPtrWriteBack(u32 fisico, u32 log2);
void VdSwap(u32 *fita, u32 *imagem, void *, void *, void *, u32 *onde, u32 *formato, u32 *cor, u32 *largura, ...); u32 XAudioRegisterRenderDriverClient(u32 *aviso, u32 *ficha); u32 XAudioSubmitRenderDriverFrame(u32 ficha, float *amostras); u32 DbgPrint(const char *, ...);
struct Estado { u32 pacote; u16 botoes; u8 lt, rt; i16 lx, ly, rx, ry; }; u32 XamInputGetState(u32 jogador, u32 marcas, struct Estado *); u32 XamInputSetState(u32 jogador, u32 marcas, void *forca); void XamLoaderLaunchTitle(const char *, u32);
enum { L = 1280, A = 720 }; static volatile u32 quadros; static u32 fita_escrita, *fita, ficha_som, fase; static float *som; static volatile u32 tocando;
volatile u32 placar[4] = {0x41523336, 0, 0, 0}; // o teste do app lê daqui: marca, quadros, botões do jogador 1, botões do jogador 2
static void vblank(u32 tipo, u32 dado) { (void)dado; if (!tipo) quadros++; }
static void mais_som(u32 dado) { // 256 amostras, 6 canais, um depois do outro; onda quadrada baixinha de 480 Hz
	(void)dado; for (u32 i = 0; i < 256; i++) { const float v = tocando ? (fase++ / 50 & 1 ? .1f : -.1f) : 0.f; som[i] = som[256 + i] = v; } XAudioSubmitRenderDriverFrame(ficha_som, som);
}
static void caixa(u32 *t, i32 x, i32 y, i32 w, i32 h, u32 c) { for (i32 j = y < 0 ? 0 : y; j < y + h && j < A; j++) for (i32 i = x < 0 ? 0 : x; i < x + w && i < L; i++) t[j * L + i] = c; }
static void mostra(u32 tela) {
	u32 imagem[6] = {0x2 | L / 32 << 22, 6 | 2 << 6 | (tela & 0xFFFFF000), (L - 1) | (A - 1) << 13, 0xC14, 0, 1 << 9}, formato = 6, cor = 0, l = L, a = A; u32 *f = fita + fita_escrita;
	VdSwap(f, imagem, 0, 0, 0, &tela, &formato, &cor, &l, &a); fita_escrita = (fita_escrita + 64) & 0xFFF; __asm__ volatile("sync"); *(volatile u32 *)0x7FC80714 = fita_escrita;
}
void principal(void) {
	const u32 telas = MmAllocatePhysicalMemoryEx(0, 2 * 0x390000, 4 | 0x20000000, 0, 0xFFFFFFFF, 0x10000), m = MmAllocatePhysicalMemoryEx(0, 0x10000, 4 | 0x20000000, 0, 0xFFFFFFFF, 0x10000); fita = (u32 *)m; som = (float *)(m + 0x8000); for (u32 i = 0; i < 0x2000; i++) ((u32 *)m)[i] = i < 0x1000 ? 0x80000000 : 0;
	VdInitializeEngines(0x4F810000, 0, 0, 0, 0); VdSetGraphicsInterruptCallback(vblank, 0); VdInitializeRingBuffer(MmGetPhysicalAddress(m), 11); VdEnableRingBufferRPtrWriteBack(MmGetPhysicalAddress(m + 0x7000), 6);
	u32 aviso[2] = {(u32)mais_som, 0}; XAudioRegisterRenderDriverClient(aviso, &ficha_som); DbgPrint("teste do Xbox 360: comecou\n");
	static struct Estado e[4]; i32 px[4] = {300, 900, 300, 900}, py[4] = {300, 300, 500, 500}; static const u32 CORES[4] = {0xFF34D27B, 0xFF4B8BFF, 0xFFFFB84A, 0xFFFF5C7A}, BOTAO[4] = {0x1000, 0x2000, 0x4000, 0x8000}, CB[4] = {0xFF3FBF4F, 0xFFE0453A, 0xFF3A6FE0, 0xFFE8C22E};
	for (u32 n = 0;; n++) {
		const u32 tela = telas + (n & 1) * 0x390000; u32 *t = (u32 *)tela; caixa(t, 0, 0, L, A, 0xFF101E18); caixa(t, (i32)(n * 8 % (L + 160)) - 160, 0, 160, 10, 0xFF7CE0A5); caixa(t, 0, A - 10, L, 10, 0xFF1E3A2C);
		for (u32 j = 0; j < 4; j++) { const u32 tem = !XamInputGetState(j, 1, &e[j]); if (!tem) { e[j].botoes = 0; continue; } i32 dx = e[j].lx / 2600, dy = e[j].ly / 2600; if (e[j].botoes & 1) dy = 10; if (e[j].botoes & 2) dy = -10; if (e[j].botoes & 4) dx = -10; if (e[j].botoes & 8) dx = 10; px[j] += dx; py[j] -= dy; if (px[j] < 0) px[j] = 0; if (px[j] > L - 90) px[j] = L - 90; if (py[j] < 20) py[j] = 20; if (py[j] > A - 110) py[j] = A - 110;
			caixa(t, px[j], py[j], 90, 90, CORES[j]); for (u32 b = 0; b < 4; b++) caixa(t, 60 + (i32)j * 300 + (i32)b * 60, 60, 44, 44, e[j].botoes & BOTAO[b] ? CB[b] : 0xFF24382E); caixa(t, 60 + (i32)j * 300, 116, e[j].lt * 100 / 255, 12, 0xFFFFFFFF); caixa(t, 180 + (i32)j * 300, 116, e[j].rt * 100 / 255, 12, 0xFFFFFFFF); }
		tocando = (e[0].botoes & 0x1000) != 0; u16 forca[2] = {e[0].botoes & 0x4000 ? 0xFFFF : 0, 0}; XamInputSetState(0, 0, forca); placar[1] = n; placar[2] = e[0].botoes; placar[3] = e[1].botoes; if ((e[0].botoes & 0x220) == 0x220) XamLoaderLaunchTitle(0, 0);
		mostra(tela); const u32 q = quadros; while (quadros == q) { u64 um = (u64)-10000; KeDelayExecutionThread(0, 0, &um); }
	}
}
