// Programa de teste do Wii U, feito do zero para o AdvanceRetro (domínio público, CC0). Não usa nada da Nintendo: pede ao sistema as
// funções que usa, pelo nome, e fala direto com elas.
// Desenha na TV e no GamePad, toca uma nota, mostra os controles e o toque, e guarda no save quantas vezes foi aberto. O estado fica em
// ESTADO, para o teste ler pela memória.
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef unsigned long long u64;

#define ESTADO ((volatile u32 *)0x30000000)
enum { MARCA, QUADROS, TEMPO, BOTOES, LX, LY, RX, RY, TOQUE, TX, TY, VEZES, PRO, PRO_TIPO, PRO_LX, CORES, SAVE_ERRO, MOV };

int OSDynLoad_Acquire(const char *, u32 *);
int OSDynLoad_FindExport(u32, int, const char *, void *);
static int (*volatile Acquire)(const char *, u32 *) = OSDynLoad_Acquire;
static int (*volatile FindExport)(u32, int, const char *, void *) = OSDynLoad_FindExport;

static void *acha(const char *lib, const char *nome)
{
	u32 h = 0;
	void *f = 0;
	Acquire(lib, &h);
	FindExport(h, 0, nome, &f);
	return f;
}
#define F(tipo, nome, args, lib) tipo(*nome) args = acha(lib, #nome)

typedef struct {
	u32 dim, width, height, depth, mips, format, aa, use, imageSize, image, mipSize, mip, tile, swizzle, alignment, pitch, mipOffset[13];
	u32 viewMip, viewFirst, viewNum, aux, auxSize, regs[5];
} Cor;

static u32 vez;

static void retangulo(u32 *tela, u32 pitch, int x, int y, int w, int h, u32 cor)
{
	for (int j = y; j < y + h; j++)
		for (int i = x; i < x + w; i++)
			tela[j * pitch + i] = (cor & 0xFFFFFF00) | vez;
}

static u32 inteiro(float v) { return (u32)(int)(v * 1000.0f); }

static short onda[3200];

void inicio(void)
{
	F(void, OSReport, (const char *, ...), "coreinit.rpl");
	F(u64, OSGetTime, (void), "coreinit.rpl");
	F(void, DCFlushRange, (void *, u32), "coreinit.rpl");
	F(int, FSInit, (void), "coreinit.rpl");
	F(int, FSAddClient, (void *, u32), "coreinit.rpl");
	F(void, FSInitCmdBlock, (void *), "coreinit.rpl");
	F(int, FSReadFile, (void *, void *, void *, u32, u32, u32, u32, u32), "coreinit.rpl");
	F(int, FSWriteFile, (void *, void *, void *, u32, u32, u32, u32, u32), "coreinit.rpl");
	F(int, FSCloseFile, (void *, void *, u32, u32), "coreinit.rpl");
	F(void, GX2Init, (void *), "gx2.rpl");
	F(void, GX2CalcSurfaceSizeAndAlignment, (void *), "gx2.rpl");
	F(void, GX2InitColorBufferRegs, (void *), "gx2.rpl");
	F(void, GX2Invalidate, (u32, void *, u32), "gx2.rpl");
	F(void, GX2CopyColorBufferToScanBuffer, (void *, u32), "gx2.rpl");
	F(void, GX2SwapScanBuffers, (void), "gx2.rpl");
	F(void, GX2Flush, (void), "gx2.rpl");
	F(void, GX2ClearColor, (void *, float, float, float, float), "gx2.rpl");
	F(void, GX2WaitForVsync, (void), "gx2.rpl");
	F(int, VPADRead, (int, void *, u32, int *), "vpad.rpl");
	F(void, KPADInit, (void), "padscore.rpl");
	F(void, WPADEnableURCC, (int), "padscore.rpl");
	F(int, KPADReadEx, (int, void *, u32, int *), "padscore.rpl");
	F(int, SAVEInit, (void), "nn_save.rpl");
	F(int, SAVEInitSaveDir, (u8), "nn_save.rpl");
	F(int, SAVEOpenFile, (void *, void *, u8, const char *, const char *, u32 *, u32), "nn_save.rpl");
	F(void, AXInit, (void), "sndcore2.rpl");
	F(void *, AXAcquireVoice, (u32, u32, u32), "sndcore2.rpl");
	F(int, AXVoiceBegin, (void *), "sndcore2.rpl");
	F(int, AXVoiceEnd, (void *), "sndcore2.rpl");
	F(void, AXSetVoiceType, (void *, u32), "sndcore2.rpl");
	F(void, AXSetVoiceVe, (void *, void *), "sndcore2.rpl");
	F(int, AXSetVoiceDeviceMix, (void *, int, int, void *), "sndcore2.rpl");
	F(void, AXSetVoiceSrcType, (void *, u32), "sndcore2.rpl");
	F(int, AXSetVoiceSrcRatio, (void *, float), "sndcore2.rpl");
	F(void, AXSetVoiceOffsets, (void *, void *), "sndcore2.rpl");
	F(void, AXSetVoiceState, (void *, u32), "sndcore2.rpl");

	for (int i = 0; i < 32; i++)
		ESTADO[i] = 0;
	OSReport("AdvanceRetro: teste do Wii U\n");

	// o save: quantas vezes este programa já foi aberto
	static u8 cliente[0x1700] __attribute__((aligned(64))), comando[0xA80] __attribute__((aligned(64)));
	static u32 dado[16] __attribute__((aligned(64)));
	u32 arquivo = 0;
	FSInit();
	FSAddClient(cliente, 0xFFFFFFFF);
	FSInitCmdBlock(comando);
	SAVEInit();
	SAVEInitSaveDir(0xFF);
	if (SAVEOpenFile(cliente, comando, 0xFF, "vezes.bin", "r", &arquivo, 0xFFFFFFFF) == 0)
	{
		FSReadFile(cliente, comando, dado, 1, 4, arquivo, 0, 0xFFFFFFFF);
		FSCloseFile(cliente, comando, arquivo, 0xFFFFFFFF);
	}
	dado[0]++;
	ESTADO[VEZES] = dado[0];
	ESTADO[SAVE_ERRO] = SAVEOpenFile(cliente, comando, 0xFF, "vezes.bin", "w", &arquivo, 0xFFFFFFFF);
	if (ESTADO[SAVE_ERRO] == 0)
	{
		FSWriteFile(cliente, comando, dado, 1, 4, arquivo, 0, 0xFFFFFFFF);
		FSCloseFile(cliente, comando, arquivo, 0xFFFFFFFF);
	}

	// som: um lá (440 Hz), sem parar
	AXInit();
	for (int i = 0; i < 3200; i++)
	{
		const int fase = (i * 440) % 32000; // triângulo
		const int v = fase < 16000 ? fase * 2 - 16000 : 48000 - fase * 2;
		onda[i] = (short)(v / 2);
	}
	DCFlushRange(onda, sizeof onda);
	void *voz = AXAcquireVoice(31, 0, 0);
	if (voz)
	{
		static struct { u16 formato, laco; u32 volta, fim, agora; void *dados; } lugar;
		static struct { u16 v, d; } volume = {0x8000, 0}, mix[6][4];
		lugar.formato = 10; // 16 bits
		lugar.laco = 1;
		lugar.fim = 3199;
		lugar.dados = onda;
		mix[0][0].v = mix[1][0].v = 0x8000;
		AXVoiceBegin(voz);
		AXSetVoiceType(voz, 0);
		AXSetVoiceVe(voz, &volume);
		AXSetVoiceDeviceMix(voz, 0, 0, mix);
		AXSetVoiceSrcType(voz, 1);
		AXSetVoiceSrcRatio(voz, 32000.0f / 32000.0f);
		AXSetVoiceOffsets(voz, &lugar);
		AXSetVoiceState(voz, 1);
		AXVoiceEnd(voz);
	}

	KPADInit();
	WPADEnableURCC(1);
	GX2Init(0);
	static Cor tela[2];
	u32 *memoria = (u32 *)0x31000000;
	for (int i = 0; i < 2; i++)
	{
		Cor *c = &tela[i];
		c->dim = 1;
		c->width = i ? 854 : 1264; // o Cemu não procura mudanças feitas pelo processador numa imagem de 1280
		c->height = i ? 480 : 711;
		c->depth = c->mips = 1;
		c->format = 0x1A; // RGBA, 8 bits cada
		c->use = 2 | 1; // para desenhar e para ler
		c->tile = 1; // em linhas
		c->viewNum = 1;
		GX2CalcSurfaceSizeAndAlignment(c);
		c->image = (u32)memoria;
		memoria += 0x200000;
		GX2InitColorBufferRegs(c);
		GX2ClearColor(c, 0, 0, 0, 1); // a imagem passa a existir na placa de vídeo
	}

	const u64 comeco = OSGetTime();
	ESTADO[MARCA] = 0x41525755; // "ARWU"
	for (u32 quadro = 0;; quadro++)
	{
		static struct { u32 hold, trig, release; float l[2], r[2], acc[3], mag, acel, xy[2], giro[3], ori[3]; u8 erro, p; u16 bruto[4], toque[4], toque2[4]; u8 resto[0x100]; } v;
		int erro = 0;
		VPADRead(0, &v, 1, &erro);
		ESTADO[BOTOES] = v.hold;
		ESTADO[LX] = inteiro(v.l[0]);
		ESTADO[LY] = inteiro(v.l[1]);
		ESTADO[RX] = inteiro(v.r[0]);
		ESTADO[RY] = inteiro(v.r[1]);
		ESTADO[TOQUE] = v.toque[2];
		if (v.toque[2])
		{
			ESTADO[TX] = v.toque[0];
			ESTADO[TY] = v.toque[1];
		}
		static u8 k[0xF0 * 4] __attribute__((aligned(32)));
		const int li = KPADReadEx(0, k, 1, &erro);
		if (li > 0 && !erro)
		{
			ESTADO[PRO_TIPO] = k[0x5C];
			ESTADO[PRO] = k[0x5C] == 31 ? *(u32 *)(k + 0x60) : *(u32 *)k;
			ESTADO[PRO_LX] = inteiro(*(float *)(k + 0x6C));
		}
		ESTADO[TEMPO] = (u32)((OSGetTime() - comeco) >> 6) / 971; // milésimos

		u32 *tv = (u32 *)tela[0].image, *gp = (u32 *)tela[1].image;
		const u32 pt = tela[0].pitch, pg = tela[1].pitch;
		vez = quadro & 0xFF; // toda a imagem muda a cada quadro (só a transparência, que a tela não mostra)
		retangulo(tv, pt, 0, 0, 1264, 711, 0x103060FF);
		retangulo(tv, pt, 0, 0, 1264, 20, 0xFF2020FF); // bordas: vermelha em cima, verde embaixo, amarelas dos lados
		retangulo(tv, pt, 0, 691, 1264, 20, 0x20FF20FF);
		retangulo(tv, pt, 0, 20, 20, 671, 0xFFFF20FF);
		retangulo(tv, pt, 1244, 20, 20, 671, 0xFFFF20FF);
		retangulo(tv, pt, 40 + (quadro * 4) % 1100, 120, 100, 100, 0xFFFFFFFF); // anda
		for (int i = 0; i < 19; i++)
			retangulo(tv, pt, 60 + i * 60, 300, 50, 50, (v.hold >> i) & 1 ? 0xFFA000FF : 0x305080FF);
		retangulo(tv, pt, 300 + (int)(v.l[0] * 90), 500 - (int)(v.l[1] * 90), 30, 30, 0x00FFFFFF);
		retangulo(tv, pt, 700 + (int)(v.r[0] * 90), 500 - (int)(v.r[1] * 90), 30, 30, 0xFF00FFFF);

		retangulo(gp, pg, 0, 0, 854, 480, 0x502060FF);
		retangulo(gp, pg, 0, 0, 854, 12, 0xFFFFFFFF);
		retangulo(gp, pg, 0, 468, 854, 12, 0xFFFFFFFF);
		retangulo(gp, pg, 30 + (quadro * 3) % 700, 60, 60, 60, 0x40FF80FF);
		if (v.toque[2])
		{
			int x = ((int)v.toque[0] - 92) * 854 / 3883, y = (4095 - 254 - (int)v.toque[1]) * 480 / 3694;
			x = x < 20 ? 20 : x > 834 ? 834 : x;
			y = y < 20 ? 20 : y > 460 ? 460 : y;
			retangulo(gp, pg, x - 20, y - 20, 40, 40, 0xFFFF00FF);
		}
		for (int i = 0; i < 2; i++)
		{
			DCFlushRange((void *)tela[i].image, tela[i].pitch * tela[i].height * 4);
			GX2Invalidate(2 | 0x40, (void *)tela[i].image, tela[i].pitch * tela[i].height * 4);
			GX2CopyColorBufferToScanBuffer(&tela[i], i ? 4 : 1);
		}
		GX2SwapScanBuffers();
		GX2Flush();
		GX2WaitForVsync();
		ESTADO[QUADROS] = quadro + 1;
	}
}
