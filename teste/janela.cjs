// O emulador compilado, com o modo integrado, dentro de uma janela do Electron, sem placa de vídeo. Os "jogos" são os
// programas livres de teste/programas. Variáveis:
//   DOLPHIN = o programa compilado (com a pasta Sys do Dolphin ao lado); SAIDA = pasta das fotos
//   MODO = gc | wii | pausado | correndo | queda | estragado; VIDEO = Vulkan | D3D | D3D12 | OGL | Software Renderer
// Linux: xvfb-run -a -s "-screen 0 1000x640x24" electron --no-sandbox teste/janela.cjs (pede imagemagick e xdotool)
// Windows: electron teste\janela.cjs. A pasta de usuário do Dolphin é uma só do teste, dentro de SAIDA.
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
const { DOLPHIN } = process.env, MODO = process.env.MODO || 'gc', VIDEO = process.env.VIDEO || 'Vulkan', SAIDA = process.env.SAIDA || path.join(os.tmpdir(), 'ar-dolphin'), USER = path.join(SAIDA, 'user'), WII = MODO === 'wii';
const sleep = ms => new Promise(r => setTimeout(r, ms)), ps = c => execFileSync('powershell', ['-NoProfile', '-Command', c], { timeout: 60000 });
const foto = n => {
  const arq = path.join(SAIDA, n + '.png');
  if (!WIN) { execFileSync('import', ['-window', 'root', arq]); return arq; }
  try { ps(`Add-Type -AssemblyName System.Windows.Forms,System.Drawing; $b=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object System.Drawing.Bitmap $b.Width,$b.Height; [System.Drawing.Graphics]::FromImage($i).CopyFromScreen(0,0,0,0,$i.Size); $i.Save('${arq}')`); } catch { console.log('    sem foto', n); }
  return arq;
};
function cor(arq, x, y) { const i = nativeImage.createFromPath(arq), L = i.getSize().width; if (!L) return [0, 0, 0]; const b = i.toBitmap(), k = (y * L + x) * 4; return [b[k + 2], b[k + 1], b[k]]; }
// o fundo dos programas de teste é azul-escuro; o do "app", cinza
// (o Vulkan por software do teste no Windows troca o vermelho pelo azul; numa placa de vídeo isso não acontece)
const nomeCor = ([r, g, b]) => (VIDEO === 'Vulkan' && WIN && r === 101 && b === 11 ? 'jogo' : b > r + 40 && b > g + 20 ? 'jogo' : Math.abs(r - 112) < 6 && Math.abs(g - 112) < 6 && Math.abs(b - 112) < 6 ? 'app' : r + g + b < 30 ? 'preto' : 'outra') + ` (${r},${g},${b})`;
const evs = []; let ruins = 0; const ok = (n, c, i = '') => { if (!c) ruins++; console.log((c ? 'OK    ' : 'FALHA ') + n + (i !== '' && i !== null && i !== undefined ? ' :: ' + i : '')); };
const ate = async (f, ms = 8000) => { const t = Date.now(); while (Date.now() - t < ms) { const r = await f(); if (r) return r; await sleep(100); } return null; };
if (!process.env.COM_PLACA) app.disableHardwareAcceleration();
process.on('unhandledRejection', e => { console.log('FALHA', e && e.stack || e); app.exit(1); });

// controles, como o app escreve
const T = '\t', ligacoes = (...l) => l.join('\n') + '\n';
const GC = (a = 'K') => ligacoes('portas\tgc\t1', `gc\t1\tButtons/A\tkey:${a}\tpad:S\tlonge:0`, 'gc\t1\tButtons/B\tkey:J\tpad:W\tlonge:1', 'gc\t1\tButtons/Start\tkey:Return\tpad:Start\tlonge:3',
  'gc\t1\tMain Stick/Up\tkey:Up\tpad:LY+\tlonge:LY+', 'gc\t1\tMain Stick/Down\tkey:Down\tpad:LY-\tlonge:LY-', 'gc\t1\tMain Stick/Left\tkey:Left\tpad:LX-\tlonge:LX-', 'gc\t1\tMain Stick/Right\tkey:Right\tpad:LX+\tlonge:LX+',
  'gc\t2\tButtons/A\tpad:S\tlonge:0', 'gc\t2\tMain Stick/Up\tpad:LY+\tlonge:LY+', 'gc\t2\tMain Stick/Right\tpad:LX+\tlonge:LX+');
const WI = (jeito, deitado) => ligacoes('portas\twii\t1', 'wii\t1\tButtons/A\tkey:K\tmouse:0\tpad:S\tlonge:0', 'wii\t1\tButtons/B\tkey:J\tmouse:1\tpad:W\tlonge:1', 'wii\t1\tButtons/1\tkey:1\tlonge:9', 'wii\t1\tButtons/2\tkey:2\tlonge:8', 'wii\t1\tButtons/+\tkey:Return\tlonge:3', 'wii\t1\tButtons/-\tkey:Backspace\tlonge:2', 'wii\t1\tButtons/Home\tkey:H',
  'wii\t1\tD-Pad/Up\tkey:T\tlonge:4', 'wii\t1\tIR/Up\tponto:Y-', 'wii\t1\tIR/Down\tponto:Y+', 'wii\t1\tIR/Left\tponto:X-', 'wii\t1\tIR/Right\tponto:X+', 'wii\t1\tPonto/Left\tkey:F\tpad:RX-\tlonge:RX-', 'wii\t1\tPonto/Right\tkey:G\tpad:RX+\tlonge:RX+', 'wii\t1\tShake/Y\tkey:Space', `wii\t1\tExtension\t=${jeito}`, 'wii\t1\tExtension/Attach MotionPlus\t=' + (process.env.SEM_MP ? 'False' : 'True'), `wii\t1\tOptions/Sideways Wiimote\t=${deitado ? 'True' : 'False'}`,
  'wii\t1\tNunchuk/Stick/Up\tkey:Up\tlonge:LY+', 'wii\t1\tNunchuk/Stick/Right\tkey:Right\tlonge:LX+', 'wii\t1\tNunchuk/Buttons/Z\tkey:Z\tlonge:12', 'wii\t1\tClassic/Buttons/A\tkey:K', 'wii\t2\tButtons/A\tlonge:0', 'wii\t2\tExtension\t=Nunchuk');

app.whenReady().then(async () => {
  fs.rmSync(USER, { recursive: true, force: true }); fs.mkdirSync(path.join(USER, 'Config'), { recursive: true });
  const BOT = path.join(SAIDA, 'controles.txt'), escreve = t => fs.writeFileSync(BOT, t); escreve(WII ? WI('Nunchuk') : GC());
  // uma configuração de controles da pessoa: não pode mudar nem atrapalhar
  const DELA = path.join(USER, 'Config', 'GCPadNew.ini'), dela = '[GCPad1]\nDevice = SDL/0/Outro\nButtons/A = `Button N`\n'; fs.writeFileSync(DELA, dela);
  const w = new BrowserWindow({ x: 0, y: 0, width: 1000, height: 640, frame: false }); await w.loadURL('data:text/html,<body style="background:%23707070;color:white;font:20px sans-serif">Barra do app</body>');
  const s = createSession({ onEvent: e => { evs.push(e); if (e.ev !== 'perf' && e.ev !== 'ack' && e.ev !== 'mem') console.log('   ', JSON.stringify(e)); }, onClose: r => console.log('    canal fechou', r) });
  const parent = w.getNativeWindowHandle().readUInt32LE(0); console.log('janela', parent, s.address);
  let jogo = path.join(__dirname, 'programas', WII ? 'teste-wii.dol' : 'teste-gamecube.dol');
  if (MODO === 'estragado') { jogo = path.join(SAIDA, 'estragado.iso'); fs.writeFileSync(jogo, crypto.randomBytes(500000)); }
  const p = spawn(DOLPHIN, ['-u', USER, '--ar-ipc', s.address, '--ar-parent', String(parent), '--ar-controles', BOT, '--config=Dolphin.Core.GFXBackend=' + VIDEO, ...(process.env.MAIS ? process.env.MAIS.split(' ') : []), '-e', jogo],
    { cwd: path.dirname(DOLPHIN), env: { ...process.env, AR_IPC_TOKEN: s.token }, windowsHide: true, stdio: process.env.IGNORA ? 'ignore' : ['ignore', fs.openSync(path.join(SAIDA, 'saida.txt'), 'w'), fs.openSync(path.join(SAIDA, 'erros.txt'), 'w')] });
  let saiu = null; p.on('exit', (c, g) => { saiu = [c, g].join(); console.log('    saiu', saiu); });
  const raw = l => s.raw(l), ack = async l => { const n = evs.length; raw(l); const c = l.split(' ')[0]; const r = await ate(() => evs.slice(n).find(e => (e.ev === 'ack' || e.ev === 'error') && e.cmd === c)); return r ? r.ev + (r.message ? ':' + r.message : '') : 'nada'; };
  const fim = () => { if (saiu === null) p.kill('SIGKILL'); console.log(ruins + ' falhas'); app.exit(ruins ? 1 : 0); };
  const h = await Promise.race([s.ready, sleep(60000).then(() => 'tempo')]); ok('hello', h && h.emu === 'dolphin' && h.proto === 1 && h.embedded, JSON.stringify(h));
  if (MODO === 'estragado') { ok('arquivo que não é jogo: o motivo chega ao app', await ate(() => evs.find(e => e.ev === 'error' && e.cmd === 'aviso' && /não abriu/.test(e.message)), 60000)); ok('e o programa fecha', await ate(() => saiu !== null, 20000), saiu); return fim(); }

  // memória do console: é nela que o programa de teste deixa o que recebeu dos controles
  const BASE = parseInt(require('./programas/estado.json')[WII ? 'wii' : 'gc'], 16);
  const le = async (i, n = 1) => { const a = (BASE + i * 4).toString(16), k = evs.length; raw(`peek ${a} ${n * 4}`); const r = await ate(() => evs.slice(k).find(e => e.ev === 'mem' && e.addr === a), 3000); return r ? r.hex.match(/.{8}/g).map(x => parseInt(x, 16)) : Array(n).fill(0); };
  const VK = { Escape: 27, F3: 114, F11: 122, k: 75, q: 81, j: 74, g: 71, t: 84, Return: 13, Right: 39, Up: 38, z: 90, space: 32, 1: 49 };
  // tecla do sistema na janela do jogo, como uma pessoa; `durante` roda com ela apertada
  const teclaBaixo = (k, baixo) => WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern void keybd_event(byte v, byte s, uint f, UIntPtr e); [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint c, uint t);'; $s=[byte][M.U]::MapVirtualKey(${VK[k]},0); [M.U]::keybd_event(${VK[k]},$s,${(k === 'Right' || k === 'Up' ? 1 : 0) + (baixo ? 0 : 2)},[UIntPtr]::Zero)`) : execFileSync('xdotool', [baixo ? 'keydown' : 'keyup', k]);
  const segurando = async (k, durante) => { teclaBaixo(k, true); await sleep(400); const r = await durante(); teclaBaixo(k, false); await sleep(300); return r; };
  const mouse = (x, y, clique = 0) => (WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);'; [M.U]::SetCursorPos(${x},${y}); ${Array(clique).fill('[M.U]::mouse_event(2,0,0,0,[UIntPtr]::Zero); [M.U]::mouse_event(4,0,0,0,[UIntPtr]::Zero);').join(' Start-Sleep -Milliseconds 90; ')}`)
    : execFileSync('xdotool', ['mousemove', String(x), String(y), ...(clique ? ['click', '--repeat', String(clique), '--delay', '80', '1'] : [])]));
  const ponto = (n, x, y) => nomeCor(cor(foto(n), x, y));

  ok('bounds', (await ack('bounds 0 60 1000 580')) === 'ack'); ok('jogo rodando', await ate(() => evs.find(e => e.ev === 'state' && e.state === 'running'), 60000));
  ok('quadros', await ate(() => evs.find(e => e.ev === 'perf' && e.vps > 1), 60000), JSON.stringify(evs.filter(e => e.ev === 'perf').slice(-1)[0])); await ack('show'); await sleep(2500);
  // 4:3 no meio de 1000x580 (a barra do app em cima): o ponto fica dentro do jogo, longe dos desenhos
  let c = ponto('1-jogo', 480, 606); ok('imagem do jogo na janela', c.startsWith('jogo'), c);
  ok('código do jogo', evs.some(e => e.ev === 'state' && /^ID-/.test(e.game)), JSON.stringify(evs.filter(e => e.game).slice(-1)));
  ok('o programa de teste roda', (await le(0))[0] === 0x41525445); const q0 = (await le(1))[0]; await sleep(1000); const q1 = (await le(1))[0]; ok('quadros do console andando', q1 > q0, q0 + ' → ' + q1);

  if (MODO === 'pausado') { ok('pausa e esconde', (await ack('pause')) === 'ack' && (await ack('hide')) === 'ack'); await sleep(800); ok('sai pausado', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); return fim(); }
  if (MODO === 'correndo') { ok('sai com o jogo rodando', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('saiu sem erro', saiu === '0,', saiu); return fim(); }
  if (MODO === 'queda') { s.close(); ok('app caiu: o emulador fecha sozinho', await ate(() => saiu !== null, 20000), saiu); return fim(); }

  mouse(500, 300, 1); await sleep(800);
  if (WII) {
    const e = async (i, j = 0) => (await le(12 + j * 12 + i))[0], sinal = v => v | 0;
    ok('controle do Wii ligado', await ate(async () => (await e(0)) === 1, 15000)); ok('Nunchuk ligado', await ate(async () => (await e(5)) === 1, 8000), [await e(5), (await e(11)).toString(16)]);
    ok('K é o A', (await segurando('k', () => e(1))) & 8); ok('J é o B', (await segurando('j', () => e(1))) & 4); ok('1 é o 1', (await segurando('1', () => e(1))) & 2);
    const a = await segurando('Right', () => e(6)), a0 = await e(6); ok('seta para a direita anda com o Nunchuk', (a >> 8) > (a0 >> 8) + 60, a0.toString(16) + ' → ' + a.toString(16));
    mouse(500, 350); await sleep(700); const m = [await e(2), sinal(await e(3)), sinal(await e(4))]; ok('apontando para o meio', m[0] === 1 && Math.abs(m[1] - 320) < 40 && Math.abs(m[2] - 240) < 70, m.join());
    mouse(700, 250); await sleep(700); const d = [await e(2), sinal(await e(3)), sinal(await e(4))]; ok('o mouse aponta: direita e para cima', d[0] === 1 && d[1] > m[1] + 80 && d[2] < m[2] - 50, d.join()); foto('2-apontando');
    // de longe: a alavanca direita empurra o ponto
    raw('input 1 0 128 128 0 128'); await sleep(500); raw('input 1 0 128 128 128 128'); await sleep(400); const l = sinal(await e(3)); await sleep(500); const l2 = sinal(await e(3)); ok('alavanca direita empurra o ponto, e ele fica', l < d[1] - 40 && Math.abs(l2 - l) < 6, [d[1], l, l2].join()); raw('input 1 off'); await segurando('g', () => 0); const l3 = sinal(await e(3)); ok('a tecla também empurra', l3 > l2 + 60, l3);
    raw('input 2 1 128 128 128 128'); ok('o jogador 2 entra, com o A apertado', await ate(async () => (await e(0, 1)) === 1 && ((await e(1, 1)) & 8), 15000)); raw('input 2 off'); ok('e sai', await ate(async () => (await e(0, 1)) === 0, 10000));
    const g = await segurando('space', async () => { let max = 0; for (let i = 0; i < 12; i++) max = Math.max(max, ...[7, 8, 9].map(() => 0), Math.abs(sinal(await e(8)))); return max; }), g0 = Math.abs(sinal(await e(8))); ok('Espaço balança o controle', g > g0 + 60, g0 + ' → ' + g);
    escreve(WI('None', true)); await ack('pads'); ok('controle deitado, sem Nunchuk', await ate(async () => (await e(5)) !== 1, 8000), await e(5)); await sleep(500); ok('deitado: o direcional gira junto', (await segurando('t', () => e(1))) & 0x0f00 && !((await segurando('t', () => e(1))) & 0x0800), (await segurando('t', () => e(1))).toString(16));
    escreve(WI('Classic')); await ack('pads'); ok('controle clássico', await ate(async () => (await e(5)) === 2, 8000), await e(5)); ok('K é o A do clássico', (await segurando('k', () => e(6))) !== 0);
  } else {
    const bot = async j => (await le(2 + j))[0], ligado = async j => ((await le(10))[0] >> j) & 1, eixo = v => (v << 24) >> 24, A = 0x1000000, B = 0x2000000, START = 0x10000000; // botões, alavanca X e Y
    ok('controle ligado', await ate(() => ligado(0), 8000)); const cartao = (await le(62))[0]; ok('memory card pronto', !(cartao >>> 31), cartao.toString(16));
    ok('K é o A', (await segurando('k', () => bot(0))) & A); ok('J é o B', (await segurando('j', () => bot(0))) & B); ok('Enter é o START', (await segurando('Return', () => bot(0))) & START); ok('soltou', !((await bot(0)) & (A | B | START)));
    ok('gravou no memory card', await ate(async () => (await le(62))[0] === 1, 8000), (await le(62))[0].toString(16));
    const d = await segurando('Right', () => bot(0)); ok('seta para a direita', eixo(d >> 8) > 60, eixo(d >> 8)); const u = await segurando('Up', () => bot(0)); ok('seta para cima', eixo(u) > 60, eixo(u));
    escreve(GC('Q')); ok('troca as teclas na hora', (await ack('pads')) === 'ack'); await sleep(500); ok('K não é mais o A', !((await segurando('k', () => bot(0))) & A)); ok('Q agora é o A', (await segurando('q', () => bot(0))) & A);
    for (const [k, f] of [['Escape', e => e.ev === 'escape'], ['F3', e => e.key === 'F3'], ['F11', e => e.key === 'F11']]) { const n = evs.length; await segurando(k, () => 0); ok('tecla ' + k + ' chega ao app', await ate(() => evs.slice(n).find(f), 3000)); }
    // quem joga de longe
    raw('input 1 1 255 0 128 128'); await sleep(400); const r = await bot(0); ok('de longe: A e alavanca na diagonal', (r & A) && eixo(r >> 8) > 40 && eixo(r) > 40, [eixo(r >> 8), eixo(r)].join()); raw('input 1 off'); await sleep(300); ok('largou', !((await bot(0)) & A));
    ok('sem o jogador 2', !(await ligado(1))); raw('input 2 1 128 128 128 128'); ok('o jogador 2 entra, com o A apertado', await ate(async () => (await ligado(1)) && ((await bot(1)) & A), 8000)); raw('input 2 off'); ok('e sai', await ate(async () => !(await ligado(1)), 8000));
    for (const l of ['input 5 0 128 128 128 128', 'input 1 70000 128 128 128 128', 'input 1 0', 'input 2 nada']) { const x = await ack(l); ok('recusa ' + l, x.startsWith('error'), x); }
  }

  // pausa, estados salvos
  for (let i = 0; i < 3; i++) { const n = evs.length; ok('pausa ' + (i + 1), (await ack('pause')) === 'ack' && await ate(() => evs.slice(n).find(e => e.state === 'paused'))); const a = (await le(1))[0]; await sleep(500); ok('parou mesmo', (await le(1))[0] === a); const m = evs.length; ok('continua ' + (i + 1), (await ack('resume')) === 'ack' && await ate(() => evs.slice(m).find(e => e.state === 'running'))); await sleep(300); }
  ok('pausa e esconde', (await ack('pause')) === 'ack' && (await ack('hide')) === 'ack'); await sleep(900); c = ponto('3-escondido', 480, 606); ok('escondido: aparece o app', c.startsWith('app'), c);
  const antes = (await le(1))[0]; let n = evs.length; ok('salva o estado, pausado', (await ack('savestate 3')) === 'ack' && await ate(() => evs.slice(n).find(e => e.ev === 'saved' && e.slot === 3), 15000));
  const pasta = path.join(USER, 'StateSaves'), arqs = () => { try { return fs.readdirSync(pasta); } catch { return []; } }; ok('arquivo e miniatura', arqs().some(f => f.endsWith('.s03')) && arqs().some(f => f.endsWith('.s03.png')), arqs().join());
  ok('volta', (await ack('show')) === 'ack' && (await ack('resume')) === 'ack'); await sleep(2000); c = ponto('4-volta', 480, 606); ok('o jogo voltou', c.startsWith('jogo'), c);
  const depois = (await le(1))[0]; n = evs.length; await ack('pause'); await ate(() => evs.slice(n).find(e => e.state === 'paused')); n = evs.length; ok('abre o estado, pausado', (await ack('loadstate 3')) === 'ack' && await ate(() => evs.slice(n).find(e => e.ev === 'loaded'), 15000)); const voltou = (await le(1))[0]; ok('o jogo voltou no tempo', depois > antes && Math.abs(voltou - antes) < 3, [antes, depois, voltou].join()); await ack('resume');
  { const x = await ack('loadstate 9'); ok('espaço vazio', x.startsWith('error'), x); }
  { fs.writeFileSync(path.join(pasta, arqs().find(f => f.endsWith('.s03')).replace('.s03', '.s04')), crypto.randomBytes(5000)); n = evs.length; await ack('loadstate 4'); ok('estado estragado: avisa e o jogo continua', await ate(() => evs.slice(n).find(e => e.ev === 'error' && e.cmd === 'loadstate'), 8000)); const a = (await le(1))[0]; await sleep(700); ok('continua rodando', (await le(1))[0] > a); }

  // tamanho e ajustes
  ok('muda de tamanho', (await ack('bounds 100 100 640 400')) === 'ack'); await sleep(2000); c = ponto('5-tamanho', 410, 476); ok('jogo no lugar novo', c.startsWith('jogo'), c); c = nomeCor(cor(path.join(SAIDA, '5-tamanho.png'), 60, 600)); ok('app em volta', c.startsWith('app'), c); await ack('bounds 0 60 1000 580');
  for (const l of ['set volume 30', 'set volume 100', 'set efb_scale 2', 'set efb_scale 1', 'set vsync 1', 'set vsync 0', 'set show_fps 0', 'set cursor 0', 'set cursor 1', 'ping']) { const r = await ack(l); ok(l, r === 'ack', r); }
  await ack('set aspect 2'); await sleep(1200); c = ponto('6-esticado', 30, 606); ok('esticado: o jogo vai até a borda', c.startsWith('jogo'), c); await ack('set aspect 0'); await sleep(1200); c = ponto('6-normal', 30, 606); ok('normal: faixa preta do lado', c.startsWith('preto') || WII, c);
  for (const i of [1, 2, 3, 0]) { ok('filtro ' + i, (await ack('set shader ' + i)) === 'ack'); await sleep(1500); c = ponto('7-filtro-' + i, 700, 550); ok('imagem com o filtro ' + i, !c.startsWith('app') && !c.startsWith('preto'), c); }
  const vel = async v => { await ack('set speed ' + v); await sleep(2500); const e = evs.filter(x => x.ev === 'perf').slice(-1)[0]; return e; };
  const meia = await vel(50); ok('metade da velocidade', meia.speed > 40 && meia.speed < 60, JSON.stringify(meia)); const livre = await vel(0); ok('sem limite', livre.speed > 110, JSON.stringify(livre)); const norma = await vel(100); ok('volta ao normal', norma.speed > 85 && norma.speed < 115, JSON.stringify(norma));
  for (const l of ['set scale 2', 'set volume 101', 'set nada 1', 'reset', 'xyz', 'bounds a b c d', 'savestate 11', 'peek 00000000 4', 'peek 817ffffc 8']) { const r = await ack(l); ok('recusa ' + l, r.startsWith('error'), r); }
  const fotos = () => { try { return fs.readdirSync(path.join(USER, 'ScreenShots'), { recursive: true }).map(String).filter(x => x.endsWith('.png')); } catch { return []; } }; ok('captura', (await ack('screenshot')) === 'ack' && await ate(() => fotos().length, 15000), fotos().join());
  await sleep(600); n = evs.length; mouse(500, 300, 2); { const x = await ate(() => evs.slice(n).find(e => e.key === 'F11'), 2500); ok(WII ? 'dois cliques no Wii são do jogo' : 'clique duplo vale F11', WII ? !x : x); }
  ok('sai', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('despediu-se', evs.some(e => e.ev === 'bye')); ok('saiu sem erro', saiu === '0,', saiu);
  ok('a configuração de controles da pessoa ficou igual', fs.readFileSync(DELA, 'utf8').replace(/\r/g, '') === dela);
  { const ini = fs.readFileSync(path.join(USER, 'Config', 'Dolphin.ini'), 'utf8') + (fs.existsSync(path.join(USER, 'Config', 'GFX.ini')) ? fs.readFileSync(path.join(USER, 'Config', 'GFX.ini'), 'utf8') : ''); ok('os ajustes do app não ficam na configuração do Dolphin', !/OnScreenDisplayMessages|BackgroundInput|AdvanceRetro|Volume/.test(ini), ini.match(/.*(OnScreenDisplayMessages|BackgroundInput|AdvanceRetro|Volume).*/)); }
  fim();
});
