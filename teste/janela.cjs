// O emulador compilado, com o modo integrado, dentro de uma janela do Electron, sem placa de vídeo. O "jogo" é o programa livre de
// teste/programas (python3 monta.py). Variáveis:
//   AZAHAR = o programa compilado; SAIDA = pasta das fotos; VIDEO = 0 (OpenGL) | 1 (Vulkan)
//   MODO = completo | reabre | pausado | correndo | reinicia | queda | estragado | protegido | instalador
// Linux: xvfb-run -a -s "-screen 0 1000x640x24" electron --no-sandbox teste/janela.cjs (pede imagemagick e xdotool)
// Windows: electron teste\\janela.cjs
const { app, BrowserWindow, nativeImage } = require('electron'); const { spawn, execFileSync } = require('child_process'); const fs = require('fs'), path = require('path');
const net = require('net'), os = require('os'), crypto = require('crypto');
const WIN = process.platform === 'win32';

// o lado do app no canal: uma conexão só, e a primeira linha tem de ser o "hello" com a senha certa
function createSession({ onEvent, onClose }) {
  const id = crypto.randomUUID(), token = crypto.randomBytes(24).toString('hex'), address = WIN ? `\\\\.\\pipe\\advanceretro-${id}` : path.join(os.tmpdir(), `advanceretro-${id}.sock`);
  let sock = null, pronto = false, oi; const ready = new Promise(r => { oi = r; });
  const srv = net.createServer(s => {
    if (sock) return s.destroy(); sock = s; s.setEncoding('utf8'); let b = '';
    s.on('data', d => { b += d; let i; while ((i = b.indexOf('\n')) >= 0) { const e = JSON.parse(b.slice(0, i)); b = b.slice(i + 1); if (pronto) onEvent(e); else if (e.ev === 'hello' && e.token === token) { pronto = true; delete e.token; oi(e); } else s.destroy(); } });
    s.on('error', () => {}); s.on('close', () => { pronto = false; onClose('desconectou'); });
  }); srv.listen(address);
  return { address, token, ready, raw: l => { if (pronto) sock.write(l + '\n'); }, close: () => { if (sock) sock.destroy(); srv.close(); } };
}
const { AZAHAR } = process.env, MODO = process.env.MODO || 'completo', VIDEO = process.env.VIDEO || '0', SAIDA = process.env.SAIDA || path.join(os.tmpdir(), 'ar-3ds');
const DADOS = path.join(SAIDA, 'dados do 3ds é'), ESTADOS = path.join(SAIDA, 'estados', 'jogo ã'), FOTOS = path.join(SAIDA, 'capturas'), PROG = path.join(__dirname, 'programas'), CODIGO = '0004000000FADE00';
const sleep = ms => new Promise(r => setTimeout(r, ms)), ps = c => execFileSync('powershell', ['-NoProfile', '-Command', c], { timeout: 60000 });
const foto = n => {
  const arq = path.join(SAIDA, n + '.png');
  if (!WIN) { execFileSync('import', ['-window', 'root', arq]); return arq; }
  try { ps(`Add-Type -AssemblyName System.Windows.Forms,System.Drawing; $b=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object System.Drawing.Bitmap $b.Width,$b.Height; [System.Drawing.Graphics]::FromImage($i).CopyFromScreen(0,0,0,0,$i.Size); $i.Save('${arq}')`); } catch { console.log('    sem foto', n); }
  return arq;
};
function cor(arq, x, y) { const i = nativeImage.createFromPath(arq), L = i.getSize().width; if (!L) return [0, 0, 0]; const b = i.toBitmap(), k = (y * L + x) * 4; return [b[k + 2], b[k + 1], b[k]]; }
// o fundo do programa de teste é azul-escuro; o do "app", cinza
const nomeCor = ([r, g, b]) => (b > r + 40 && b > g + 20 ? 'jogo' : Math.abs(r - 112) < 6 && Math.abs(g - 112) < 6 && Math.abs(b - 112) < 6 ? 'app' : r + g + b < 30 ? 'preto' : 'outra') + ` (${r},${g},${b})`;
const pontos = arq => { const i = nativeImage.createFromPath(arq), { width: L, height: H } = i.getSize(), b = i.toBitmap(); return { L, H, px: (x, y) => { const k = (y * L + x) * 4; return [b[k + 2], b[k + 1], b[k]]; } }; };
const achaCor = (arq, f) => { const { L, H, px } = pontos(arq); let n = 0; for (let y = 60; y < H; y++) for (let x = 0; x < L; x++) if (f(px(x, y))) n++; return n; };
// onde está a tela de baixo: o azul dela é o único com 90
const daBaixo = arq => { const { L, H, px } = pontos(arq); let a = L, b = H, c = 0, d = 0; for (let y = 60; y < H; y++) for (let x = 0; x < L; x++) { const [r, , z] = px(x, y); if (z === 90 && r === 16) { a = Math.min(a, x); b = Math.min(b, y); c = Math.max(c, x + 1); d = Math.max(d, y + 1); } } return { x: a, y: b, w: c - a, h: d - b }; };
// o quadrado do programa de teste, desenhado pela placa de vídeo
const laranja = arq => achaCor(arq, ([r, g, b]) => r > 200 && g > 90 && g < 170 && b < 80);
const evs = []; let ruins = 0; const ok = (n, c, i = '') => { if (!c) ruins++; console.log((c ? 'OK    ' : 'FALHA ') + n + (i !== '' && i !== null && i !== undefined ? ' :: ' + i : '')); return !!c; };
const ate = async (f, ms = 8000) => { const t = Date.now(); while (Date.now() - t < ms) { const r = await f(); if (r) return r; await sleep(100); } return null; };
if (!process.env.COM_PLACA) app.disableHardwareAcceleration();
process.on('unhandledRejection', e => { console.log('FALHA', e && e.stack || e); app.exit(1); });

// controles, como o app escreve
const L4 = (a, t, p) => ['Up', 'Down', 'Left', 'Right'].map((d, i) => `n3ds\t1\t${a}/${d}\tkey:${t[i]}\tpad:${p}${['Y+', 'Y-', 'X-', 'X+'][i]}\tlonge:${p}${['Y+', 'Y-', 'X-', 'X+'][i]}`);
const CONTROLES = (a = 'K') => ['# teste', `n3ds\t1\tA\tkey:${a}\tpad:E\tlonge:0`, 'n3ds\t1\tB\tkey:J\tpad:S\tlonge:1', 'n3ds\t1\tX\tkey:I\tpad:N\tlonge:8', 'n3ds\t1\tY\tkey:U\tpad:W\tlonge:9', 'n3ds\t1\tL\tkey:Q\tpad:LB\tlonge:10', 'n3ds\t1\tR\tkey:E\tpad:RB\tlonge:11', 'n3ds\t1\tZL\tkey:1\tpad:LT\tlonge:12', 'n3ds\t1\tZR\tkey:3\tpad:RT\tlonge:13',
  'n3ds\t1\tStart\tkey:Return\tpad:Start\tlonge:3', 'n3ds\t1\tSelect\tkey:Backspace\tpad:Back\tlonge:2', 'n3ds\t1\tUp\tkey:Up\tpad:Up\tlonge:4', 'n3ds\t1\tRight\tkey:Right\tpad:Right\tlonge:7', ...L4('Circle', 'WSAD', 'L'), ...L4('CStick', 'TGFH', 'R'), 'n3ds\t1\tScreen\tkey:Space\tpad:R3',
  'n3ds\t1\tNada\tkey:1', 'n3ds\t1\tB\tkey:Inventada', 'n3ds\t9\tA\tkey:P', 'lixo', ''].join('\n');

app.whenReady().then(async () => {
  for (const p of [DADOS, path.dirname(ESTADOS), FOTOS]) fs.rmSync(p, { recursive: true, force: true }); for (const p of [DADOS, ESTADOS, FOTOS]) fs.mkdirSync(p, { recursive: true });
  // o Azahar comum da pessoa: a configuração dele não pode mudar nem atrapalhar
  const INI = path.join(DADOS, 'config', 'qt-config.ini'), dela = '[Renderer]\nuse_vsync_new=false\nresolution_factor=7\n'; fs.mkdirSync(path.dirname(INI), { recursive: true }); fs.writeFileSync(INI, dela);
  const BOT = path.join(SAIDA, 'controles é.txt'), escreve = t => fs.writeFileSync(BOT, t); escreve(CONTROLES());
  const w = new BrowserWindow({ x: 0, y: 0, width: 1000, height: 640, frame: false }); await w.loadURL('data:text/html,<body style="background:%23707070;color:white;font:20px sans-serif">Barra do app</body>');
  const nova = () => createSession({ onEvent: e => { evs.push(e); if (!/^(perf|ack|mem)$/.test(e.ev)) console.log('   ', JSON.stringify(e)); }, onClose: r => console.log('    canal fechou', r) }); let s = nova();
  const parent = w.getNativeWindowHandle().readUInt32LE(0); console.log('janela', parent, s.address);
  let jogo = path.join(SAIDA, 'jogo de teste é.3ds'); const B3 = fs.readFileSync(path.join(PROG, 'teste-3ds.3ds')); if (MODO === 'protegido') B3[0x4000 + 0x18F] = 2; if (MODO === 'instalador') { jogo = path.join(SAIDA, 'instalador é.CIA'); fs.copyFileSync(path.join(PROG, 'teste-3ds.cia'), jogo); } else fs.writeFileSync(jogo, MODO === 'estragado' ? Buffer.alloc(70000, 7) : B3);
  const abre = () => spawn(AZAHAR, ['--ar-ipc', s.address, '--ar-parent', String(parent), '--ar-controles', BOT, '--ar-dados', DADOS, '--ar-estados', ESTADOS, '--ar-capturas', FOTOS, '--ar-desenho', VIDEO, '--ar-idioma', '9', jogo],
    { cwd: SAIDA, env: { ...process.env, AR_IPC_TOKEN: s.token }, windowsHide: true, stdio: ['ignore', fs.openSync(path.join(SAIDA, 'saida.txt'), 'w'), fs.openSync(path.join(SAIDA, 'erros.txt'), 'w')] }); let p = abre();
  let saiu = null; const vigia = () => p.on('exit', (c, g) => { saiu = [c, g].join(); console.log('    saiu', saiu); }); vigia();
  const raw = l => s.raw(l), ack = async l => { const n = evs.length; raw(l); const c = l.split(' ')[0]; const r = await ate(() => evs.slice(n).find(e => (e.ev === 'ack' || e.ev === 'error') && e.cmd === c)); return r ? r.ev + (r.message ? ':' + r.message : '') : 'nada'; };
  const fim = () => { if (saiu === null) p.kill('SIGKILL'); console.log(ruins + ' falhas'); app.exit(ruins ? 1 : 0); };
  const h = await Promise.race([s.ready, sleep(60000).then(() => 'tempo')]); ok('hello', h && h.emu === 'azahar' && h.proto === 1 && h.embedded, JSON.stringify(h));
  if (MODO === 'estragado' || MODO === 'protegido') { ok('o motivo chega ao app', await ate(() => evs.find(e => e.ev === 'error' && e.cmd === 'aviso' && (MODO === 'protegido' ? /protegido/ : /não parece um jogo/).test(e.message)), 60000)); ok('e o programa fecha', await ate(() => saiu !== null, 20000), saiu); return fim(); }

  // memória do console: é nela que o programa de teste deixa o que recebeu
  const mem = async (pos, tam) => { const a = (0x120000 + pos).toString(16).padStart(8, '0'), k = evs.length; raw(`peek ${a} ${tam}`); const r = await ate(() => evs.slice(k).find(e => e.ev === 'mem' && e.addr === a), 3000); return r ? Buffer.from(r.hex, 'hex') : Buffer.alloc(tam); };
  const u32 = async pos => (await mem(pos, 4)).readUInt32LE(0), quadros = () => u32(4), bot = () => u32(8), circ = async () => { const b = await mem(12, 4); return [b.readInt16LE(0), b.readInt16LE(2)]; }, cst = async () => { const b = await mem(16, 4); return [b.readInt16LE(0), b.readInt16LE(2)]; }, zz = async () => (await u32(20)) & 0xC000, toque = async () => { const b = await mem(24, 8); return [b.readUInt16LE(0), b.readUInt16LE(2), b.readUInt32LE(4)]; };
  const VK = { BackSpace: 8, Escape: 27, F3: 114, F11: 122, k: 75, q: 81, j: 74, w: 87, d: 68, Return: 13, Right: 39, Up: 38, p: 80, u: 85, space: 32, i: 73 };
  const vk = k => { const v = VK[k] ?? (/^[a-z0-9]$/i.test(k) ? k.toUpperCase().charCodeAt(0) : 0); if (!v) throw new Error('tecla sem número: ' + k); return v; };
  // tecla do sistema na janela do jogo, como uma pessoa; `durante` roda com ela apertada
  const teclaBaixo = (k, baixo) => WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern void keybd_event(byte v, byte s, uint f, UIntPtr e); [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint c, uint t);'; $s=[byte][M.U]::MapVirtualKey(${vk(k)},0); [M.U]::keybd_event(${vk(k)},$s,${(k === 'Right' || k === 'Up' ? 1 : 0) + (baixo ? 0 : 2)},[UIntPtr]::Zero)`) : execFileSync('xdotool', [baixo ? 'keydown' : 'keyup', k]);
  const segurando = async (k, durante) => { teclaBaixo(k, true); await sleep(400); const r = await durante(); teclaBaixo(k, false); await sleep(300); return r; };
  const mouse = (x, y, clique = 0) => (WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);'; [M.U]::SetCursorPos(${x},${y}); ${Array(clique).fill('[M.U]::mouse_event(2,0,0,0,[UIntPtr]::Zero); [M.U]::mouse_event(4,0,0,0,[UIntPtr]::Zero);').join(' Start-Sleep -Milliseconds 90; ')}`)
    : execFileSync('xdotool', ['mousemove', String(x), String(y), ...(clique ? ['click', '--repeat', String(clique), '--delay', '80', '1'] : [])]));
  const clica = (x, y, baixo) => (WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);'; [M.U]::SetCursorPos(${x},${y}); [M.U]::mouse_event(${baixo ? 2 : 4},0,0,0,[UIntPtr]::Zero)`) : execFileSync('xdotool', ['mousemove', String(x), String(y), baixo ? 'mousedown' : 'mouseup', '1']));
  const ponto = (n, x, y) => nomeCor(cor(foto(n), x, y));
  const inicio = async () => {
    ok('bounds', (await ack('bounds 0 60 1000 580')) === 'ack'); for (const l of ['set screen 1', 'set scale 1', 'set filter 0', 'set volume 80']) await ack(l);
    return ok('jogo rodando', await ate(() => evs.find(e => e.ev === 'state' && e.state === 'running'), 60000));
  };
  if (!await inicio()) return fim();
  ok('o programa de teste roda', await ate(async () => (await u32(0)) === 0x33445241, 10000)); ok('quadros', await ate(() => evs.find(e => e.ev === 'perf' && e.vps > 1), 20000), JSON.stringify(evs.filter(e => e.ev === 'perf').slice(-1)[0])); await sleep(1500);
  // a de cima, grande, à esquerda; a de baixo, pequena, no canto direito
  let c = ponto('1-jogo', 60, 480); ok('a tela de cima', c.startsWith('jogo'), c); const ARQ = path.join(SAIDA, '1-jogo.png'); c = nomeCor(cor(ARQ, 500, 20)); ok('a barra do app continua à vista', c.startsWith('app'), c);
  ok('código do jogo', evs.some(e => e.ev === 'state' && e.game === CODIGO), JSON.stringify(evs.filter(e => e.game).slice(-1))); ok('o programa não achou problema', (await u32(0x2C)) === 0, 'erro ' + await u32(0x2C));
  { const a = await quadros(); await sleep(1000); const b = await quadros(); ok('quadros do console andando', b > a, a + ' → ' + b); }
  { const e = await ate(() => evs.filter(e => e.ev === 'perf' && e.fps > 1).slice(-1)[0], 5000); ok('conta os quadros do jogo', e, JSON.stringify(e)); }
  if (MODO === 'pausado') { ok('pausa e esconde', (await ack('pause')) === 'ack' && (await ack('hide')) === 'ack'); await sleep(800); ok('sai pausado', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('saiu sem erro', saiu === '0,', saiu); return fim(); }
  if (MODO === 'correndo') { ok('sai com o jogo rodando', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('saiu sem erro', saiu === '0,', saiu); return fim(); }
  if (MODO === 'reinicia') { for (let i = 0; i < 4; i++) { const a = await quadros(); ok('reinicia ' + (i + 1), (await ack('reset')) === 'ack'); await sleep(3000); const b = await quadros(); ok('começou de novo', b > 0 && b < Math.max(a, 200), a + ' → ' + b); c = ponto('r' + i, 60, 480); ok('com imagem', c.startsWith('jogo'), c); } await ack('stop'); await ate(() => saiu !== null, 20000); ok('saiu sem erro', saiu === '0,', saiu); return fim(); }
  if (MODO === 'queda') { s.close(); ok('app caiu: o emulador fecha sozinho', await ate(() => saiu !== null, 20000), saiu); return fim(); }
  if (MODO === 'instalador') { // instala na primeira vez; na segunda, abre o que já está no cartão
    const inst = path.join(DADOS, 'sdmc', 'Nintendo 3DS', '0'.repeat(32), '0'.repeat(32), 'title', '00040000', '00fade00', 'content'), quando = () => fs.statSync(path.join(inst, fs.readdirSync(inst).find(n => n.endsWith('.app')))).mtimeMs, a = quando(); ok('instalado no cartão SD', a > 0, fs.readdirSync(inst).join()); ok('sem marca de pela metade', !fs.readdirSync(path.join(DADOS, 'advanceretro')).some(n => n.startsWith('instalando')));
    await ack('stop'); await ate(() => saiu !== null, 20000); s.close(); saiu = null; evs.length = 0; s = nova(); p = abre(); vigia(); await s.ready; ok('abre de novo', await inicio()); ok('sem instalar outra vez', quando() === a); await ack('stop'); await ate(() => saiu !== null, 20000); return fim();
  }
  if (MODO === 'reabre') { // o cartão SD é o da pasta, e o estado salvo abre na outra vez
    const ab = await u32(0x28); let n = evs.length; await ack('savestate 2'); ok('salva', await ate(() => evs.slice(n).find(e => e.ev === 'saved'), 15000)); const a = await quadros(); await ack('stop'); await ate(() => saiu !== null, 20000); s.close();
    saiu = null; evs.length = 0; s = nova(); p = abre(); vigia(); ok('abre de novo', await Promise.race([s.ready, sleep(30000)])); await inicio(); await ate(async () => (await u32(0x28)) > 0, 15000); ok('o cartão SD lembrou da outra vez', (await u32(0x28)) === ab + 1, ab + ' → ' + await u32(0x28));
    ok('começou do zero', (await quadros()) < a); await sleep(600); { const n = laranja(foto('7-segunda')); ok('o desenho da placa está certo na segunda vez', n > 5000, n); } n = evs.length; await ack('loadstate 2'); ok('volta ao estado da outra vez', await ate(() => evs.slice(n).find(e => e.ev === 'loaded'), 15000)); await sleep(300); const b = await quadros(); ok('no ponto certo', b >= a - 60 && b < a + 120, a + ' ' + b); await sleep(700); c = ponto('8-reaberto', 60, 480); ok('com imagem', c.startsWith('jogo'), c); { const n = laranja(path.join(SAIDA, '8-reaberto.png')); ok('e as cores certas', n > 5000, n); } await ack('stop'); await ate(() => saiu !== null, 20000); return fim();
  }

  mouse(300, 200, 1); await sleep(800);
  const A = 1, B = 2, SEL = 4, START = 8, DIR = 16, CIMA = 64, R = 256, L = 512, X = 1024, Y = 2048, so = async () => (await bot()) & 0xFFF;
  ok('nada apertado', (await so()) === 0, (await bot()).toString(16)); ok('o som chega à saída', (await u32(0x3C)) > 1000, await u32(0x3C)); { const b = await mem(32, 6), g = [b.readInt16LE(0), b.readInt16LE(2), b.readInt16LE(4)]; ok('parado na mesa: só a gravidade', Math.abs(g[0]) < 40 && Math.abs(g[1]) > 400 && Math.abs(g[2]) < 40, g.join()); }
  for (const [k, v, n] of [['k', A, 'A'], ['j', B, 'B'], ['i', X, 'X'], ['q', L, 'L'], ['e', R, 'R'], ['Return', START, 'Start'], ['BackSpace', SEL, 'Select'], ['Up', CIMA, 'cima'], ['Right', DIR, 'direita']]) { const r = await segurando(k, so); ok(k + ' é o ' + n, r === v, r.toString(16)); }
  ok('1 e 3 são o ZL e o ZR', (await segurando('1', zz)) === 0x4000 && (await segurando('3', zz)) === 0x8000);
  { const a = await segurando('w', circ), b = await segurando('a', circ), d = await segurando('t', cst), e = await segurando('f', cst); ok('W e A mexem no direcional', a[1] > 130 && Math.abs(a[0]) < 10 && b[0] < -130, [a, b].join(' ')); ok('T e F mexem na alavanca C', d[1] > 130 && e[0] < -130, [d, e].join(' ')); }
  { teclaBaixo('k', true); await sleep(700); const f = foto('2-verde'); teclaBaixo('k', false); const g = achaCor(f, ([r, g, b]) => g > 180 && r < 80 && b < 80), l = laranja(ARQ); ok('o A muda a cor do desenho da placa de vídeo', g > 5000 && l > 5000, l + ' ' + g); }
  escreve(CONTROLES('P')); ok('troca as teclas na hora', (await ack('pads')) === 'ack'); ok('K não é mais o A', !(await segurando('k', so))); ok('P agora é o A', (await segurando('p', so)) === A);
  for (const [k, f] of [['Escape', e => e.ev === 'escape'], ['F3', e => e.key === 'F3'], ['F11', e => e.key === 'F11']]) { const n = evs.length; await segurando(k, () => 0); ok('tecla ' + k + ' chega ao app', await ate(() => evs.slice(n).find(f), 3000)); }
  // a caneta: pelo mouse em cima da tela de baixo e pelo app (quem joga de longe)
  { const t = daBaixo(foto('3-telas')); console.log('    tela de baixo em', JSON.stringify(t)); const mx = Math.round(t.x + t.w / 4), my = Math.round(t.y + t.h / 2); clica(mx, my, true); await sleep(400); const b = await toque(); clica(mx, my, false); await sleep(400); const d = await toque(); ok('o mouse é a caneta', b[2] === 1 && Math.abs(b[0] - 80) < 6 && Math.abs(b[1] - 120) < 6 && d[2] === 0, b.join() + ' ' + d.join()); }
  { const e = evs.filter(e => e.ev === 'touch').slice(-1)[0], t = daBaixo(foto('3-telas')); ok('diz onde está a tela de toque', e && Math.abs(e.x / 10 - t.x) < 4 && Math.abs(60 + e.y * 0.058 - t.y) < 4 && Math.abs(e.w / 10 - t.w) < 5, JSON.stringify(e)); }
  raw('touch 750 250'); await sleep(400); { const b = await toque(); raw('touch off'); await sleep(400); const d = await toque(); ok('toque pelo app', b[2] === 1 && Math.abs(b[0] - 240) < 6 && Math.abs(b[1] - 60) < 6 && d[2] === 0, b.join() + ' ' + d.join()); }
  raw('input 1 4097 255 0 128 128'); await sleep(400); { const b = await so(), a = await circ(), z = await zz(); ok('de longe: A, ZL e o direcional na diagonal', b === A && a[0] > 90 && a[1] > 90 && z === 0x4000, [b, a, z].join()); } raw('input 1 off'); await sleep(300); ok('largou', !(await so()));
  for (const l of ['input 5 0 128 128 128 128', 'input 1 70000 128 128 128 128', 'input 1 0', 'touch 2000 3']) { const x = await ack(l); ok('recusa ' + l, x.startsWith('error'), x); }

  // o jogo pede um texto
  { let n = evs.length; await segurando('u', () => 0); const e = await ate(() => evs.slice(n).find(e => e.ev === 'keyboard'), 5000); ok('o jogo pede um texto', e && e.max === 8 && e.hint === 'Nome do jogador' && e.cancel === true && !e.error, JSON.stringify(e)); n = evs.length; await ack('text 1 ' + Buffer.from('comprido demais').toString('hex')); ok('texto comprido: pede de novo, com o motivo', await ate(() => evs.slice(n).find(e => e.ev === 'keyboard' && /comprido/.test(e.error)), 4000));
    ok('responde', (await ack('text 1 ' + Buffer.from('João ção').toString('hex'))) === 'ack'); ok('o jogo recebeu', await ate(async () => (await u32(0x30)) === 1, 6000)); const t = (await mem(0x40, 16)).toString('utf16le'); ok('com os acentos', t === 'João ção' && (await u32(0x38)) === 8, t);
    n = evs.length; await segurando('u', () => 0); ok('pede outra vez', await ate(() => evs.slice(n).find(e => e.ev === 'keyboard'), 5000)); await ack('text 0'); ok('desistir também volta ao jogo', await ate(async () => (await u32(0x30)) === 2 && (await u32(0x34)) === 1, 6000), await u32(0x34)); ok('text sem ninguém pedir não atrapalha', (await ack('text 1 41')) === 'ack'); ok('recusa texto torto', (await ack('text 1 4')).startsWith('error')); }

  // pausa e estados salvos
  for (let i = 0; i < 3; i++) { const n = evs.length; ok('pausa ' + (i + 1), (await ack('pause')) === 'ack' && await ate(() => evs.slice(n).find(e => e.state === 'paused'))); const a = await quadros(); await sleep(500); ok('parou mesmo', (await quadros()) === a); const m = evs.length; ok('continua ' + (i + 1), (await ack('resume')) === 'ack' && await ate(() => evs.slice(m).find(e => e.state === 'running'))); await sleep(300); }
  await ack('pause'); await sleep(700); c = ponto('4-pausado', 60, 480); ok('pausado: a imagem do jogo fica', c.startsWith('jogo'), c); await ack('bounds 0 60 990 570'); await sleep(500); c = ponto('4-pausado-tamanho', 60, 480); ok('pausado e com outro tamanho: a imagem continua', c.startsWith('jogo'), c); await ack('bounds 0 60 1000 580');
  ok('esconde', (await ack('hide')) === 'ack'); await sleep(900); c = ponto('5-escondido', 60, 480); ok('escondido: aparece o app', c.startsWith('app'), c);
  const antes = await quadros(); let n = evs.length; ok('salva o estado, pausado', (await ack('savestate 3')) === 'ack' && await ate(() => evs.slice(n).find(e => e.ev === 'saved' && e.slot === 3), 15000)); ok('salvar não faz o jogo andar', (await quadros()) === antes); ok('com o nome certo', fs.existsSync(path.join(ESTADOS, CODIGO + '.03.cst')), fs.readdirSync(ESTADOS).join());
  { const i = nativeImage.createFromPath(path.join(ESTADOS, '3.png')), t = i.getSize(), b = i.toBitmap(), k = (Math.floor(t.height * 0.7) * t.width + 12) * 4; ok('a miniatura tem a imagem do jogo', t.width >= 200 && b[k] > 80 && b[k] > b[k + 2] + 40, JSON.stringify(t) + ' ' + [b[k + 2], b[k + 1], b[k]]); }
  ok('volta', (await ack('show')) === 'ack' && (await ack('resume')) === 'ack'); await sleep(2000); c = ponto('6-volta', 60, 480); ok('o jogo voltou', c.startsWith('jogo'), c);
  const depois = await quadros(); n = evs.length; await ack('pause'); await ate(() => evs.slice(n).find(e => e.state === 'paused')); n = evs.length; ok('abre o estado, pausado', (await ack('loadstate 3')) === 'ack' && await ate(() => evs.slice(n).find(e => e.ev === 'loaded'), 15000)); const voltou = await quadros(); ok('o jogo voltou no tempo', depois > antes && voltou === antes, [antes, depois, voltou].join()); await sleep(400); ok('e continua pausado', (await quadros()) === voltou); await ack('resume'); await sleep(1000); c = ponto('6-estado', 60, 480); ok('com imagem', c.startsWith('jogo'), c); { const n = laranja(path.join(SAIDA, '6-estado.png')); ok('e as cores certas', n > 5000, n); } ok('e andando', (await quadros()) > voltou);
  { n = evs.length; ok('salva o estado, jogando', (await ack('savestate 1')) === 'ack' && await ate(() => evs.slice(n).find(e => e.ev === 'saved' && e.slot === 1), 15000)); n = evs.length; ok('abre o estado, jogando', (await ack('loadstate 1')) === 'ack' && await ate(() => evs.slice(n).find(e => e.ev === 'loaded'), 15000)); await sleep(500); ok('os controles continuam', (await segurando('p', so)) === A); ok('o som também', (await u32(0x3C)) > 1000, await u32(0x3C)); }
  { const x = await ack('loadstate 9'); ok('espaço vazio', x.startsWith('error'), x); }
  { const f = path.join(ESTADOS, CODIGO + '.05.cst'), b = fs.readFileSync(path.join(ESTADOS, CODIGO + '.01.cst')); b.fill(0x11, 12, 32); fs.writeFileSync(f, b); const a = await quadros(); n = evs.length; raw('loadstate 5'); const e = await ate(() => evs.slice(n).find(e => e.ev === 'error'), 8000); await sleep(400); ok('estado de outra versão: avisa e o jogo continua', e && /outra versão/.test(e.message) && (await quadros()) > a, e && e.message);
    const g = fs.readFileSync(path.join(ESTADOS, CODIGO + '.01.cst')); fs.writeFileSync(path.join(ESTADOS, CODIGO + '.06.cst'), g.subarray(0, g.length >> 1)); n = evs.length; raw('loadstate 6'); const q = await ate(() => evs.slice(n).find(e => e.ev === 'error'), 8000); await sleep(3000); ok('estado estragado: avisa e o jogo segue', q && /estragado/.test(q.message) && saiu === null && (await quadros()) > 0, q && q.message); }

  // tamanho e ajustes
  ok('muda de tamanho', (await ack('bounds 100 100 640 400')) === 'ack'); await sleep(1500); c = ponto('7-tamanho', 140, 390); ok('jogo no lugar novo', c.startsWith('jogo'), c); c = nomeCor(cor(path.join(SAIDA, '7-tamanho.png'), 60, 600)); ok('app em volta', c.startsWith('app'), c); await ack('bounds 0 60 1000 580');
  for (let i = 0; i < 5; i++) { ok('telas ' + i, (await ack('set screen ' + i)) === 'ack'); await sleep(700); const g = achaCor(foto('t' + i), ([r, g, b]) => b > r + 40 && b > g + 20); ok('com imagem', g > 60000, g); } await ack('set screen 1');
  { n = evs.length; await segurando('space', () => 0); ok('a tecla troca as telas e avisa o app', await ate(() => evs.slice(n).find(e => e.ev === 'screen' && e.swap === 1), 3000)); await sleep(600); const t = foto('t-trocadas'); ok('a de baixo ficou grande', nomeCor(cor(t, 150, 300)).startsWith('jogo') && cor(t, 150, 300)[2] === 90, cor(t, 150, 300).join()); await ack('set swap 0'); }
  for (const l of ['set scale 3', 'set filter 4', 'set filter 0', 'set smooth 0', 'set smooth 1', 'set stereo 1', 'set stereo 2', 'set depth 60', 'set stereo 0', 'set scale 1', 'set speed 200', 'set speed 0', 'set speed 100', 'set volume 30', 'set vsync 0', 'set vsync 1', 'set cursor 0', 'set cursor 1', 'ping']) { const r = await ack(l), a = await quadros(); await sleep(450); ok(l, r === 'ack' && (await quadros()) > a, r); } await sleep(500); c = ponto('8-normal', 60, 480); ok('imagem depois dos ajustes', c.startsWith('jogo'), c);
  { const a = await u32(0x28), q = await quadros(); ok('reinicia', (await ack('reset')) === 'ack'); await sleep(3000); const b = await quadros(); ok('começou de novo', b > 0 && b < q, q + ' → ' + b); ok('e o cartão SD lembrou', (await u32(0x28)) === a + 1, a + ' → ' + await u32(0x28)); ok('os controles continuam', (await segurando('p', so)) === A); c = ponto('9-reiniciado', 60, 480); ok('com imagem', c.startsWith('jogo'), c); }
  for (const l of ['set scale 11', 'set volume 101', 'set nada 1', 'xyz', 'bounds a b c d', 'savestate 11', 'peek 00000000 4', 'peek 00120000 17', 'peek zz 4', 'set speed 401']) { const r = await ack(l); ok('recusa ' + l, r.startsWith('error'), r); }
  const fotos = () => fs.readdirSync(FOTOS).filter(x => /^3DS-.*\.png$/.test(x)); ok('captura', (await ack('screenshot')) === 'ack' && fotos().length === 1, fotos().join());
  await sleep(600); n = evs.length; mouse(300, 200, 2); ok('clique duplo vale F11', await ate(() => evs.slice(n).find(e => e.key === 'F11'), 2500));
  ok('sai', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('despediu-se', evs.some(e => e.ev === 'bye')); ok('saiu sem erro', saiu === '0,', saiu);
  ok('a configuração do Azahar da pessoa ficou igual', fs.readFileSync(INI, 'utf8') === dela && fs.readdirSync(path.dirname(INI)).length === 1, fs.readdirSync(path.dirname(INI)).join()); console.log('    pastas:', fs.readdirSync(DADOS).join(' '));
  fim();
});
