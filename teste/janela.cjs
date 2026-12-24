// O emulador compilado, com o modo integrado, dentro de uma janela do Electron, sem placa de vídeo. Os "jogos" são os
// programas livres de teste/programas. Variáveis:
//   FLYCAST = o programa compilado; SAIDA = pasta das fotos
//   MODO = disco | pausado | correndo | reinicia | antigo (CARTAO = um memory card com o save do teste) | queda | estragado; VIDEO = vulkan | d3d11 | opengl
// Linux: xvfb-run -a -s "-screen 0 1000x640x24" electron --no-sandbox teste/janela.cjs (pede imagemagick e xdotool)
// Windows: electron teste\janela.cjs (usa o emu.cfg e a pasta data ao lado do programa)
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
const { FLYCAST } = process.env, MODO = process.env.MODO || 'disco', VIDEO = process.env.VIDEO || (WIN ? 'd3d11' : 'vulkan'), SAIDA = process.env.SAIDA || path.join(os.tmpdir(), 'ar-dc');
const XDG = path.join(SAIDA, 'config'), CFGDIR = WIN ? path.dirname(FLYCAST) : path.join(XDG, 'flycast'), DATA = path.join(CFGDIR, 'data');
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
const evs = []; let ruins = 0; let aoFalhar = () => {}; const ok = (n, c, i = '') => { if (!c && !ruins++) aoFalhar(); console.log((c ? 'OK    ' : 'FALHA ') + n + (i !== '' && i !== null && i !== undefined ? ' :: ' + i : '')); return !!c; };
const ate = async (f, ms = 8000) => { const t = Date.now(); while (Date.now() - t < ms) { const r = await f(); if (r) return r; await sleep(100); } return null; };
if (!process.env.COM_PLACA) app.disableHardwareAcceleration();
process.on('unhandledRejection', e => { console.log('FALHA', e && e.stack || e); app.exit(1); });

// controles, como o app escreve
const T = '\t', CONTROLES = (x = 'K', portas = 1) => ['# teste', `portas\t${portas}`, `dc\t1\tA\tkey:${x}\tpad:S\tlonge:0`, 'dc\t1\tX\tkey:J\tpad:W\tlonge:1', 'dc\t1\tB\tkey:L\tpad:E\tlonge:8', 'dc\t1\tStart\tkey:Return\tpad:Start\tlonge:3', 'dc\t1\tL\tkey:Q\tpad:LT\tlonge:12',
  'dc\t1\tR\tkey:E\tpad:RT\tlonge:13', 'dc\t1\tUp\tkey:Up\tpad:Up\tlonge:4', 'dc\t1\tRight\tkey:Right\tpad:Right\tlonge:7', 'dc\t1\tStick/Up\tkey:W\tpad:LY+\tlonge:LY+', 'dc\t1\tStick/Down\tkey:S\tpad:LY-\tlonge:LY-', 'dc\t1\tStick/Left\tkey:A\tpad:LX-\tlonge:LX-',
  'dc\t1\tStick/Right\tkey:D\tpad:LX+\tlonge:LX+', 'dc\t2\tA\tpad:S\tlonge:0', 'dc\t2\tX\tpad:W\tlonge:1', 'dc\t1\tNada\tkey:1', 'dc\t1\tA\tkey:Inventada', 'dc\t9\tA\tkey:K', 'lixo', ''].join('\n');

app.whenReady().then(async () => {
  for (const d of [DATA, ...(WIN ? [] : [path.join(XDG, 'dados', 'flycast')])]) { fs.rmSync(d, { recursive: true, force: true }); fs.mkdirSync(d, { recursive: true }); }
  // o que a pessoa ajustou no Flycast comum: não pode mudar nem atrapalhar (nem o que ela escolheu só para este jogo)
  const INI = path.join(CFGDIR, 'emu.cfg'), dela = '[ARTE-00001]\nconfig.rend.Resolution = 960\nconfig.rend.ScreenStretching = 150\n\n[config]\nDreamcast.Language = 1\naica.Volume = 63\nrend.Resolution = 1440\n\n[window]\nfullscreen = yes\nwidth = 300\n\n'; fs.writeFileSync(INI, dela);
  if (MODO === 'antigo') fs.copyFileSync(process.env.CARTAO, path.join(WIN ? DATA : path.join(XDG, 'dados', 'flycast'), 'ARTE-00001_vmu_save_A1.bin'));
  const SAVES = path.join(SAIDA, 'memory cards'); fs.rmSync(SAVES, { recursive: true, force: true }); fs.mkdirSync(SAVES);
  const BOT = path.join(SAIDA, 'controles.txt'), escreve = t => fs.writeFileSync(BOT, t); escreve(CONTROLES());
  const w = new BrowserWindow({ x: 0, y: 0, width: 1000, height: 640, frame: false }); await w.loadURL('data:text/html,<body style="background:%23707070;color:white;font:20px sans-serif">Barra do app</body>');
  const s = createSession({ onEvent: e => { evs.push(e); if (e.ev !== 'perf' && e.ev !== 'ack' && e.ev !== 'mem') console.log('   ', JSON.stringify(e)); }, onClose: r => console.log('    canal fechou', r) });
  const parent = w.getNativeWindowHandle().readUInt32LE(0); console.log('janela', parent, s.address);
  let jogo = path.join(__dirname, 'programas', 'teste-dreamcast', 'teste-dreamcast.gdi');
  if (MODO === 'estragado') { jogo = path.join(SAIDA, 'estragado.cdi'); fs.writeFileSync(jogo, crypto.randomBytes(500000)); }
  const p = spawn(FLYCAST, ['--ar-ipc', s.address, '--ar-parent', String(parent), '--ar-controles', BOT, '--ar-saves', SAVES, '--ar-video', VIDEO, jogo],
    { cwd: path.dirname(FLYCAST), env: { ...process.env, XDG_CONFIG_HOME: XDG, XDG_DATA_HOME: path.join(XDG, 'dados'), AR_IPC_TOKEN: s.token }, windowsHide: true, stdio: process.env.IGNORA ? 'ignore' : ['ignore', fs.openSync(path.join(SAIDA, 'saida.txt'), 'w'), fs.openSync(path.join(SAIDA, 'erros.txt'), 'w')] });
  let saiu = null; p.on('exit', (c, g) => { saiu = [c, g].join(); console.log('    saiu', saiu); });
  const raw = l => s.raw(l), ack = async l => { const n = evs.length; raw(l); const c = l.split(' ')[0]; const r = await ate(() => evs.slice(n).find(e => (e.ev === 'ack' || e.ev === 'error') && e.cmd === c)); return r ? r.ev + (r.message ? ':' + r.message : '') : 'nada'; };
  const fim = () => { if (saiu === null) p.kill('SIGKILL'); console.log(ruins + ' falhas'); app.exit(ruins ? 1 : 0); };
  // ficou preso: mostra onde cada parte do programa está
  const pilha = () => { if (!WIN || saiu !== null || !process.env.SIMBOLOS) return; try { console.log(execFileSync('C:\\Program Files (x86)\\Windows Kits\\10\\Debuggers\\x64\\cdb.exe', ['-p', String(p.pid), '-y', process.env.SIMBOLOS, '-c', '~*kn 40; qd'], { timeout: 120000 }).toString().slice(0, 30000)); } catch (e) { console.log('sem pilha', String(e).slice(0, 300)); } };
  const h = await Promise.race([s.ready, sleep(60000).then(() => 'tempo')]); ok('hello', h && h.emu === 'flycast' && h.proto === 1 && h.embedded, JSON.stringify(h));
  if (MODO === 'estragado') { ok('arquivo que não é jogo: o motivo chega ao app', await ate(() => evs.find(e => e.ev === 'error' && e.cmd === 'aviso' && /não abriu/.test(e.message)), 60000)); ok('e o programa fecha', await ate(() => saiu !== null, 20000), saiu); return fim(); }

  // memória do console: é nela que o programa de teste deixa o que recebeu dos controles
  const BASE = parseInt(require('./programas/estado.json').estado, 16);
  const le = async (i, n = 1) => { const a = (BASE + i * 4).toString(16).padStart(8, '0'), k = evs.length; raw(`peek ${a} ${n * 4}`); const r = await ate(() => evs.slice(k).find(e => e.ev === 'mem' && e.addr === a), 3000); return r ? r.hex.match(/.{8}/g).map(x => Buffer.from(x, 'hex').readUInt32LE(0)) : Array(n).fill(0); };
  const VK = { Escape: 27, F3: 114, F11: 122, k: 75, q: 81, j: 74, w: 87, d: 68, Return: 13, Right: 39, Up: 38, p: 80 };
  // tecla do sistema na janela do jogo, como uma pessoa; `durante` roda com ela apertada
  const teclaBaixo = (k, baixo) => WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern void keybd_event(byte v, byte s, uint f, UIntPtr e); [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint c, uint t);'; $s=[byte][M.U]::MapVirtualKey(${VK[k]},0); [M.U]::keybd_event(${VK[k]},$s,${(k === 'Right' || k === 'Up' ? 1 : 0) + (baixo ? 0 : 2)},[UIntPtr]::Zero)`) : execFileSync('xdotool', [baixo ? 'keydown' : 'keyup', k]);
  const segurando = async (k, durante) => { teclaBaixo(k, true); await sleep(400); const r = await durante(); teclaBaixo(k, false); await sleep(300); return r; };
  const mouse = (x, y, clique = 0) => (WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);'; [M.U]::SetCursorPos(${x},${y}); ${Array(clique).fill('[M.U]::mouse_event(2,0,0,0,[UIntPtr]::Zero); [M.U]::mouse_event(4,0,0,0,[UIntPtr]::Zero);').join(' Start-Sleep -Milliseconds 90; ')}`)
    : execFileSync('xdotool', ['mousemove', String(x), String(y), ...(clique ? ['click', '--repeat', String(clique), '--delay', '80', '1'] : [])]));
  const ponto = (n, x, y) => nomeCor(cor(foto(n), x, y));


  ok('bounds', (await ack('bounds 0 60 1000 580')) === 'ack'); for (const l of ['set scale 2', 'set aspect 0', 'set texture 1', 'set volume 80']) await ack(l);
  aoFalhar = pilha; // a primeira falha de cada rodada mostra onde o emulador estava
  if (!ok('jogo rodando', await ate(() => evs.find(e => e.ev === 'state' && e.state === 'running'), 60000))) return fim();
  ok('quadros', await ate(() => evs.find(e => e.ev === 'perf' && e.vps > 1), 60000), JSON.stringify(evs.filter(e => e.ev === 'perf').slice(-1)[0])); await ack('show'); await sleep(1500);
  // 640x480 em 1000x580 (a barra do app em cima): o ponto fica dentro do jogo, longe dos desenhos
  let c = ponto('1-jogo', 234, 543); ok('imagem do jogo na janela', c.startsWith('jogo'), c); c = nomeCor(cor(path.join(SAIDA, '1-jogo.png'), 500, 30)); ok('a barra do app continua à vista', c.startsWith('app'), c);
  ok('código do jogo', evs.some(e => e.ev === 'state' && e.game === 'ARTE-00001'), JSON.stringify(evs.filter(e => e.game).slice(-1)));
  ok('o programa de teste roda', (await le(0))[0] === 0x41525445); const q0 = (await le(1))[0]; await sleep(1000); const q1 = (await le(1))[0]; ok('quadros do console andando', q1 > q0, q0 + ' → ' + q1); ok('um controle ligado', (await le(11))[0] === 1, (await le(11))[0]);

  if (MODO === 'pausado') { ok('pausa e esconde', (await ack('pause')) === 'ack' && (await ack('hide')) === 'ack'); await sleep(800); ok('sai pausado', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('saiu sem erro', saiu === '0,', saiu); return fim(); }
  if (MODO === 'correndo') { ok('sai com o jogo rodando', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('saiu sem erro', saiu === '0,', saiu); return fim(); }
  if (MODO === 'reinicia') { if (process.env.VEL) await ack('set speed ' + process.env.VEL); for (let i = 0; i < 4; i++) { const a = (await le(1))[0]; ok('reinicia ' + (i + 1), (await ack('reset')) === 'ack'); await sleep(2500); const b = (await le(1))[0]; ok('começou de novo', b > 0 && b < Math.max(a, 200), a + ' → ' + b + ' ' + JSON.stringify(evs.filter(x => x.ev === 'perf').slice(-1)[0])); } await ack('stop'); await ate(() => saiu !== null, 20000); return fim(); }
  // o memory card que a pessoa já tinha no lugar comum do Flycast é lido de lá, e o novo fica na pasta do app
  if (MODO === 'antigo') { ok('achou o save antigo', (await le(5))[0] === 2, (await le(5))[0]); await ack('stop'); await ate(() => saiu !== null, 20000); ok('e copiou para a pasta do app', fs.existsSync(path.join(SAVES, 'ARTE-00001_vmu_save_A1.bin'))); ok('sem tirar o antigo', fs.existsSync(path.join(WIN ? DATA : path.join(XDG, 'dados', 'flycast'), 'ARTE-00001_vmu_save_A1.bin'))); return fim(); }
  if (MODO === 'queda') { s.close(); ok('app caiu: o emulador fecha sozinho', await ate(() => saiu !== null, 20000), saiu); return fim(); }

  mouse(500, 300, 1); await sleep(800);
  const A = 4, X = 0x400, START = 8, CIMA = 0x10, DIR = 0x80, bot = async () => (await le(2))[0], alav = async () => le(3, 2), gat = async () => le(6, 2);
  ok('nada apertado', (await bot()) === 0, (await bot()).toString(16)); { const a = await alav(); ok('alavanca no meio', Math.abs(a[0] - 128) < 3 && Math.abs(a[1] - 128) < 3, a.join()); }
  ok('K é o A', (await segurando('k', bot)) === A); ok('J é o X', (await segurando('j', bot)) === X); { const g = await segurando('q', gat); ok('Q é o gatilho L', g[0] > 250 && g[1] === 0, g.join()); } ok('Enter é o START', (await segurando('Return', bot)) === START); ok('soltou', !(await bot()));
  ok('gravou no memory card', await ate(async () => (await le(5))[0] === 1, 8000), (await le(5))[0].toString(16));
  ok('seta para a direita', (await segurando('Right', bot)) === DIR); ok('seta para cima', (await segurando('Up', bot)) === CIMA);
  { const a = await segurando('w', alav), b = await segurando('d', alav); ok('W leva a alavanca para cima', a[1] < 10 && Math.abs(a[0] - 128) < 3, a.join()); ok('D leva a alavanca para a direita', b[0] > 245 && Math.abs(b[1] - 128) < 3, b.join()); }
  escreve(CONTROLES('P')); ok('troca as teclas na hora', (await ack('pads')) === 'ack'); ok('K não é mais o A', !(await segurando('k', bot))); ok('P agora é o A', (await segurando('p', bot)) === A);
  for (const [k, f] of [['Escape', e => e.ev === 'escape'], ['F3', e => e.key === 'F3'], ['F11', e => e.key === 'F11']]) { const n = evs.length; await segurando(k, () => 0); ok('tecla ' + k + ' chega ao app', await ate(() => evs.slice(n).find(f), 3000)); }
  // quem joga de longe: o celular é o jogador 1, e o amigo, o 2 (o console vê o controle dele chegar)
  raw('input 1 4097 255 0 128 128'); await sleep(400); { const b = await bot(), a = await alav(), g = await gat(); ok('de longe: A, gatilho e alavanca na diagonal', b === A && a[0] > 200 && a[1] < 60 && g[0] > 250, [b.toString(16), ...a, ...g].join()); } raw('input 1 off'); await sleep(300); ok('largou', !(await bot()));
  ok('o jogador 2 ainda não existe', (await le(8))[0] === 0xffffffff); raw('input 2 2 128 128 128 128'); ok('o amigo aperta o X no controle 2', await ate(async () => (await le(8))[0] === X, 5000), (await le(8))[0].toString(16)); ok('dois controles', (await le(11))[0] === 2); ok('sem mexer no 1', (await bot()) === 0); raw('input 2 off'); await sleep(400); ok('e larga', (await le(8))[0] === 0);
  ok('o memory card continua lá', (await le(5))[0] === 1);
  for (const l of ['input 5 0 128 128 128 128', 'input 1 70000 128 128 128 128', 'input 1 0', 'input 2 nada']) { const x = await ack(l); ok('recusa ' + l, x.startsWith('error'), x); }

  // pausa, estados salvos
  for (let i = 0; i < 3; i++) { const n = evs.length; ok('pausa ' + (i + 1), (await ack('pause')) === 'ack' && await ate(() => evs.slice(n).find(e => e.state === 'paused'))); const a = (await le(1))[0]; await sleep(500); ok('parou mesmo', (await le(1))[0] === a); const m = evs.length; ok('continua ' + (i + 1), (await ack('resume')) === 'ack' && await ate(() => evs.slice(m).find(e => e.state === 'running'))); await sleep(300); }
  await ack('pause'); await sleep(700); c = ponto('2-pausado', 234, 543); ok('pausado: a imagem do jogo fica, sem escurecer', c.startsWith('jogo') && cor(path.join(SAIDA, '2-pausado.png'), 234, 543)[2] > 90, c);
  ok('esconde', (await ack('hide')) === 'ack'); await sleep(900); c = ponto('3-escondido', 234, 543); ok('escondido: aparece o app', c.startsWith('app'), c);
  const antes = (await le(1))[0]; let n = evs.length; ok('salva o estado, pausado', (await ack('savestate 3')) === 'ack' && await ate(() => evs.slice(n).find(e => e.ev === 'saved' && e.slot === 3), 15000)); ok('salvar não faz o jogo andar', (await le(1))[0] === antes);
  const DADOS = WIN ? DATA : path.join(XDG, 'dados', 'flycast'), pasta = DADOS, est = n => path.join(pasta, 'teste-dreamcast' + (n > 1 ? '_' + (n - 1) : '') + '.state'), arqs = () => { try { return fs.readdirSync(pasta); } catch { return []; } }; ok('arquivo do estado', arqs().includes('teste-dreamcast_2.state'), arqs().join());
  { const f = fs.readFileSync(est(3)), i = nativeImage.createFromBuffer(f.subarray(24, 24 + f.readUInt32LE(20))), t = i.getSize(), b = i.toBitmap(), k = (Math.floor(t.height * 0.8) * t.width + 60) * 4; ok('a miniatura dentro dele tem a imagem do jogo', t.width >= 480 && b[k] > 80 && b[k] > b[k + 2] + 40, JSON.stringify(t)); }
  ok('volta', (await ack('show')) === 'ack' && (await ack('resume')) === 'ack'); await sleep(2000); c = ponto('4-volta', 234, 543); ok('o jogo voltou', c.startsWith('jogo'), c);
  const depois = (await le(1))[0]; n = evs.length; await ack('pause'); await ate(() => evs.slice(n).find(e => e.state === 'paused')); n = evs.length; ok('abre o estado, pausado', (await ack('loadstate 3')) === 'ack' && await ate(() => evs.slice(n).find(e => e.ev === 'loaded'), 15000)); await sleep(400); const voltou = (await le(1))[0]; ok('o jogo voltou no tempo', depois > antes && voltou >= antes && voltou - antes < 5, [antes, depois, voltou].join()); await sleep(400); ok('e continua pausado', (await le(1))[0] === voltou); await ack('resume');
  { n = evs.length; await sleep(300); ok('salva o estado, jogando', (await ack('savestate 1')) === 'ack' && await ate(() => evs.slice(n).find(e => e.ev === 'saved' && e.slot === 1), 15000)); n = evs.length; ok('abre o estado, jogando', (await ack('loadstate 1')) === 'ack' && await ate(() => evs.slice(n).find(e => e.ev === 'loaded'), 15000)); }
  { const x = await ack('loadstate 9'); ok('espaço vazio', x.startsWith('error'), x); }
  { fs.writeFileSync(est(4), crypto.randomBytes(5000)); n = evs.length; await ack('loadstate 4'); ok('estado estragado: avisa e o jogo continua', await ate(() => evs.slice(n).find(e => e.ev === 'error' && e.cmd === 'loadstate'), 8000)); const a = (await le(1))[0]; await sleep(700); ok('continua rodando', (await le(1))[0] > a); }
  { const bom = fs.readFileSync(est(3)); fs.writeFileSync(est(5), bom.subarray(0, Math.floor(bom.length / 2))); n = evs.length; await ack('loadstate 5'); ok('estado cortado no meio: avisa', await ate(() => evs.slice(n).find(e => e.ev === 'error' && e.cmd === 'loadstate'), 8000)); await sleep(1500); const a = (await le(1))[0]; await sleep(700); ok('e o jogo roda', saiu === null && (await le(1))[0] !== a, saiu); }

  // som: no Linux, o SDL grava num arquivo o que tocaria (16 bits, dois canais)
  if (process.env.SDL_DISKAUDIOFILE) {
    const SOM = process.env.SDL_DISKAUDIOFILE, forca = async f => { const de = fs.statSync(SOM).size; await f(); const b = fs.readFileSync(SOM).subarray(de - de % 4); let m = 0; for (let i = 0; i + 1 < b.length; i += 2) m = Math.max(m, Math.abs(b.readInt16LE(i))); return m; };
    const toca = () => segurando('p', () => sleep(900)); await ack('set volume 100'); const quieto = await forca(() => sleep(600)), alto = await forca(toca); await ack('set volume 40'); const baixo = await forca(toca); await ack('set volume 0'); const mudo = await forca(toca); await ack('set volume 100');
    ok('sem apertar, silêncio', quieto < 50, quieto); ok('o A toca a nota', alto > 2000, alto); ok('volume 40 toca mais baixo', baixo > 50 && baixo < alto * 0.6, baixo); ok('volume 0 é mudo', mudo < 50, mudo);
  }
  // tamanho e ajustes
  ok('muda de tamanho', (await ack('bounds 100 100 640 400')) === 'ack'); await sleep(2000); c = ponto('5-tamanho', 230, 440); ok('jogo no lugar novo', c.startsWith('jogo'), c); c = nomeCor(cor(path.join(SAIDA, '5-tamanho.png'), 60, 600)); ok('app em volta', c.startsWith('app'), c); await ack('bounds 0 60 1000 580');
  for (const l of ['set volume 30', 'set volume 100', 'set scale 4', 'set scale 1', 'set vsync 1', 'set vsync 0', 'set show_fps 1', 'set show_fps 0', 'set cursor 0', 'set cursor 1', 'ping']) { const r = await ack(l); ok(l, r === 'ack', r); }
  c = ponto('6-normal', 40, 543); ok('normal: faixa preta do lado', c.startsWith('preto'), c); await ack('set aspect 2'); await sleep(1200); c = ponto('6-esticado', 40, 543); ok('esticado: o jogo vai até a borda', c.startsWith('jogo'), c); await ack('set aspect 1'); await sleep(1200); c = ponto('6-largo', 40, 543); ok('16:9: o jogo vai até a borda', c.startsWith('jogo'), c); await ack('set aspect 0');
  for (const l of ['set texture 4', 'set texture 1', 'set exact 1', 'set exact 0']) { ok(l, (await ack(l)) === 'ack'); await sleep(2500); c = ponto('7-' + l.slice(4).replace(' ', '-'), 234, 543); ok('imagem com ' + l.slice(4), c.startsWith('jogo'), c); }
  const vel = async v => { await ack('set speed ' + v); await sleep(2800); return evs.filter(x => x.ev === 'perf').slice(-1)[0]; };
  const meia = await vel(50); ok('metade da velocidade', meia.speed > 40 && meia.speed < 60, JSON.stringify(meia)); const livre = await vel(0); ok('sem limite', livre.speed > 110, JSON.stringify(livre)); const norma = await vel(100); ok('volta ao normal', norma.speed > 85 && norma.speed < 115, JSON.stringify(norma));
  // reiniciar: a memória do jogo começa de novo, e os ajustes do app continuam valendo
  await vel(50); { const a = (await le(1))[0]; ok('reinicia', (await ack('reset')) === 'ack'); await sleep(2500); const b = (await le(1))[0]; ok('começou de novo', b > 0 && b < a, a + ' → ' + b); ok('e achou o save de antes', (await le(5))[0] === 2); ok('com os dois controles', (await le(11))[0] === 2, (await le(11))[0]); await sleep(2500); const e = evs.filter(x => x.ev === 'perf').slice(-1)[0]; ok('a velocidade escolhida continua', e.speed > 40 && e.speed < 60, JSON.stringify(e)); } await vel(100);
  for (const l of ['set scale 9', 'set volume 101', 'set nada 1', 'xyz', 'bounds a b c d', 'savestate 11', 'peek 00000000 4', 'peek 8cfffffc 8']) { const r = await ack(l); ok('recusa ' + l, r.startsWith('error'), r); }
  const fotos = () => { try { return fs.readdirSync(path.join(DADOS, 'capturas')).filter(x => x.endsWith('.png')); } catch { return []; } }; ok('captura', (await ack('screenshot')) === 'ack' && await ate(() => fotos().length, 15000), fotos().join());
  await sleep(600); n = evs.length; mouse(500, 300, 2); ok('clique duplo vale F11', await ate(() => evs.slice(n).find(e => e.key === 'F11'), 2500));
  ok('sai', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('despediu-se', evs.some(e => e.ev === 'bye')); ok('saiu sem erro', saiu === '0,', saiu);
  ok('a configuração da pessoa ficou igual', fs.readFileSync(INI, 'utf8') === dela); { const l = fs.readdirSync(SAVES); ok('os memory cards estão na pasta do app', l.join() === 'ARTE-00001_vmu_save_A1.bin,vmu_save_B1.bin' && !arqs().some(x => /vmu_save/.test(x)), l.join()); }
  fim();
});
