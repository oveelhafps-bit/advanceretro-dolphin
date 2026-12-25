// O emulador compilado, com o modo integrado, dentro de uma janela do Electron, sem placa de vídeo. O "jogo" é o programa livre de
// teste/programas. Variáveis:
//   CEMU = o programa compilado; SAIDA = pasta das fotos e da configuração
//   MODO = jogo | pausado | correndo | reinicia | queda | estragado | trancado
// Linux: xvfb-run -a -s "-screen 0 1000x640x24" electron --no-sandbox teste/janela.cjs (pede imagemagick e xdotool)
// Windows: electron teste\janela.cjs (usa a pasta "portable" ao lado do programa)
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
const { CEMU } = process.env, MODO = process.env.MODO || 'jogo', SAIDA = process.env.SAIDA || path.join(os.tmpdir(), 'ar-wiiu');
const XDG = path.join(SAIDA, 'dados'), CASA = WIN ? path.join(path.dirname(CEMU), 'portable') : path.join(XDG, 'Cemu');
const sleep = ms => new Promise(r => setTimeout(r, ms)), ps = c => execFileSync('powershell', ['-NoProfile', '-Command', c], { timeout: 60000 });
const foto = n => {
  const arq = path.join(SAIDA, n + '.png');
  if (!WIN) { execFileSync('import', ['-window', 'root', arq]); return arq; }
  try { ps(`Add-Type -AssemblyName System.Windows.Forms,System.Drawing; $b=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object System.Drawing.Bitmap $b.Width,$b.Height; [System.Drawing.Graphics]::FromImage($i).CopyFromScreen(0,0,0,0,$i.Size); $i.Save('${arq}')`); } catch { console.log('    sem foto', n); }
  return arq;
};
function cor(arq, x, y) { const i = nativeImage.createFromPath(arq), L = i.getSize().width; if (!L) return [0, 0, 0]; const b = i.toBitmap(), k = (y * L + x) * 4; return [b[k + 2], b[k + 1], b[k]]; }
// a TV do programa de teste é azul, e o GamePad, roxo; o fundo do "app", cinza
const perto = (c, x) => c.every((v, i) => Math.abs(v - x[i]) < 16);
const nomeCor = c => (perto(c, [16, 48, 96]) ? 'tv' : perto(c, [80, 32, 96]) ? 'gamepad' : perto(c, [112, 112, 112]) ? 'app' : c[0] + c[1] + c[2] < 30 ? 'preto' : 'outra') + ` (${c.join()})`;
const evs = []; let ruins = 0; const ok = (n, c, i = '') => { if (!c) ruins++; console.log((c ? 'OK    ' : 'FALHA ') + n + (i !== '' && i !== null && i !== undefined ? ' :: ' + i : '')); };
const ate = async (f, ms = 8000) => { const t = Date.now(); while (Date.now() - t < ms) { const r = await f(); if (r) return r; await sleep(100); } return null; };
if (!process.env.COM_PLACA) app.disableHardwareAcceleration();
process.on('unhandledRejection', e => { console.log('FALHA', e && e.stack || e); app.exit(1); });

// controles, como o app escreve
const T = '\t', CONTROLES = (x = 'K', portas = 1) => ['# teste', `portas\t${portas}`, `wiiu\t1\tA\tkey:${x}\tpad:E\tlonge:8`, 'wiiu\t1\tB\tkey:L\tpad:S\tlonge:0', 'wiiu\t1\tX\tkey:I\tpad:N\tlonge:9', 'wiiu\t1\tY\tkey:J\tpad:W\tlonge:1', 'wiiu\t1\tPlus\tkey:Return\tpad:Start\tlonge:3',
  'wiiu\t1\tMinus\tkey:Backspace\tpad:Back\tlonge:2', 'wiiu\t1\tZL\tkey:Q\tpad:LT\tlonge:12', 'wiiu\t1\tZR\tkey:E\tpad:RT\tlonge:13', 'wiiu\t1\tUp\tkey:Up\tpad:Up\tlonge:4', 'wiiu\t1\tRight\tkey:Right\tpad:Right\tlonge:7', 'wiiu\t1\tLStick/Up\tkey:W\tpad:LY+\tlonge:LY+',
  'wiiu\t1\tLStick/Down\tkey:S\tpad:LY-\tlonge:LY-', 'wiiu\t1\tLStick/Left\tkey:A\tpad:LX-\tlonge:LX-', 'wiiu\t1\tLStick/Right\tkey:D\tpad:LX+\tlonge:LX+', 'wiiu\t1\tRStick/Right\tkey:H\tpad:RX+\tlonge:RX+', 'wiiu\t1\tScreen\tkey:T', 'wiiu\t2\tA\tpad:E\tlonge:8', 'wiiu\t2\tLStick/Right\tpad:LX+\tlonge:LX+',
  'wiiu\t1\tNada\tkey:1', 'wiiu\t1\tA\tkey:Inventada', 'wiiu\t9\tA\tkey:K', 'lixo', ''].join('\n');

app.whenReady().then(async () => {
  fs.mkdirSync(SAIDA, { recursive: true });
  if (!process.env.GUARDA) fs.rmSync(CASA, { recursive: true, force: true }); fs.mkdirSync(CASA, { recursive: true });
  // o que a pessoa ajustou no Cemu comum: não pode mudar nem atrapalhar
  const INI = path.join(CASA, 'settings.xml'), dela = '<?xml version="1.0" encoding="UTF-8"?>\n<content>\n    <mlc_path></mlc_path>\n    <fullscreen>true</fullscreen>\n    <console_language>1</console_language>\n    <Graphic><api>0</api><VSync>2</VSync><UpscaleFilter>3</UpscaleFilter></Graphic>\n    <Audio><api>0</api><TVVolume>13</TVVolume><TVDevice>{nenhum}</TVDevice></Audio>\n</content>\n'; fs.writeFileSync(INI, dela);
  fs.mkdirSync(path.join(CASA, 'controllerProfiles'), { recursive: true }); const PERFIL = path.join(CASA, 'controllerProfiles', 'controller0.xml'), perfil = '<?xml version="1.0"?>\n<emulated_controller><type>Wii U Pro Controller</type></emulated_controller>\n'; fs.writeFileSync(PERFIL, perfil);
  const BOT = path.join(SAIDA, 'controles.txt'), escreve = t => fs.writeFileSync(BOT, t); escreve(CONTROLES());
  const w = new BrowserWindow({ x: 0, y: 0, width: 1000, height: 640, frame: false }); await w.loadURL('data:text/html,<body style="background:%23707070;color:white;font:20px sans-serif">Barra do app</body>');
  const s = createSession({ onEvent: e => { evs.push(e); if (e.ev !== 'perf' && e.ev !== 'ack' && e.ev !== 'mem') console.log('   ', JSON.stringify(e)); }, onClose: r => console.log('    canal fechou', r) });
  const parent = w.getNativeWindowHandle().readUInt32LE(0); console.log('janela', parent, s.address);
  let jogo = path.join(__dirname, 'programas', 'teste-wiiu', 'code', 'teste.rpx');
  if (MODO === 'estragado') { jogo = path.join(SAIDA, 'estragado.wua'); fs.writeFileSync(jogo, crypto.randomBytes(500000)); }
  const p = spawn(CEMU, ['--ar-ipc', s.address, '--ar-parent', String(parent), '--ar-controles', BOT, '--ar-idioma', 'pt', jogo],
    { cwd: path.dirname(CEMU), env: { ...process.env, XDG_DATA_HOME: XDG, AR_IPC_TOKEN: s.token }, windowsHide: true, stdio: process.env.IGNORA ? 'ignore' : ['ignore', fs.openSync(path.join(SAIDA, 'saida.txt'), 'w'), fs.openSync(path.join(SAIDA, 'erros.txt'), 'w')] });
  let saiu = null; p.on('exit', (c, g) => { saiu = [c, g].join(); console.log('    saiu', saiu); });
  const raw = l => s.raw(l), ack = async l => { const n = evs.length; raw(l); const c = l.split(' ')[0]; const r = await ate(() => evs.slice(n).find(e => (e.ev === 'ack' || e.ev === 'error') && e.cmd === c)); return r ? r.ev + (r.message ? ':' + r.message : '') : 'nada'; };
  const fim = () => { if (saiu === null) p.kill('SIGKILL'); console.log(ruins + ' falhas'); app.exit(ruins ? 1 : 0); };
  const h = await Promise.race([s.ready, sleep(60000).then(() => 'tempo')]); ok('hello', h && h.emu === 'cemu' && h.proto === 1 && h.embedded, JSON.stringify(h));
  if (MODO === 'estragado') { ok('arquivo que não é jogo: o motivo chega ao app', await ate(() => evs.find(e => e.ev === 'error' && e.cmd === 'aviso' && /não abriu/.test(e.message)), 60000)); ok('e o programa fecha', await ate(() => saiu !== null, 20000), saiu); return fim(); }

  // memória do console: é nela que o programa de teste deixa o que recebeu dos controles
  const MARCA = 0, QUADROS = 1, TEMPO = 2, BOTOES = 3, LX = 4, RX = 6, TOQUE = 8, VEZES = 11, PRO = 12, PRO_TIPO = 13;
  const le = async (i, n = 1) => { const a = (0x30000000 + i * 4).toString(16).padStart(8, '0'), k = evs.length; raw(`peek ${a} ${n * 4}`); const r = await ate(() => evs.slice(k).find(e => e.ev === 'mem' && e.addr === a), 3000); return r ? r.hex.match(/.{8}/g).map(x => parseInt(x, 16) | 0) : Array(n).fill(0); };
  const VK = { Escape: 27, F3: 114, F11: 122, k: 75, q: 81, j: 74, w: 87, d: 68, h: 72, t: 84, Return: 13, Right: 39, Up: 38, p: 80 };
  const teclaBaixo = (k, baixo) => WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern void keybd_event(byte v, byte s, uint f, UIntPtr e); [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint c, uint t);'; $s=[byte][M.U]::MapVirtualKey(${VK[k]},0); [M.U]::keybd_event(${VK[k]},$s,${(k === 'Right' || k === 'Up' ? 1 : 0) + (baixo ? 0 : 2)},[UIntPtr]::Zero)`) : execFileSync('xdotool', [baixo ? 'keydown' : 'keyup', k]);
  const segurando = async (k, durante) => { teclaBaixo(k, true); await sleep(400); const r = await durante(); teclaBaixo(k, false); await sleep(300); return r; };
  const mouse = (x, y, clique = 0) => (WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);'; [M.U]::SetCursorPos(${x},${y}); ${Array(clique).fill('[M.U]::mouse_event(2,0,0,0,[UIntPtr]::Zero); [M.U]::mouse_event(4,0,0,0,[UIntPtr]::Zero);').join(' Start-Sleep -Milliseconds 90; ')}`)
    : execFileSync('xdotool', ['mousemove', String(x), String(y), ...(clique ? ['click', '--repeat', String(clique), '--delay', '80', '1'] : [])]));
  const ponto = (n, x, y) => nomeCor(cor(foto(n), x, y)), veja = (n, x, y) => nomeCor(cor(path.join(SAIDA, n + '.png'), x, y));

  ok('bounds', (await ack('bounds 0 60 1000 580')) === 'ack'); for (const l of ['set screen 0', 'set aspect 0', 'set filter 1', 'set volume 80', 'set controls 0']) raw(l);
  ok('jogo rodando', await ate(() => evs.find(e => e.ev === 'state' && e.state === 'running'), 90000));
  ok('quadros', await ate(() => evs.find(e => e.ev === 'perf' && e.fps > 1), 60000), JSON.stringify(evs.filter(e => e.ev === 'perf').slice(-1)[0])); await ack('show'); await sleep(1500);
  let c = ponto('1-jogo', 950, 406); ok('imagem da TV na janela', c.startsWith('tv'), c); c = veja('1-jogo', 500, 30); ok('a barra do app continua à vista', c.startsWith('app'), c);
  ok('código do jogo', evs.some(e => e.ev === 'state' && e.game === '00050000-1AD7E570'), JSON.stringify(evs.filter(e => e.game).slice(-1)));
  ok('o programa de teste roda', (await le(MARCA))[0] === 0x41525755); const q0 = (await le(QUADROS))[0]; await sleep(1000); const q1 = (await le(QUADROS))[0]; ok('quadros do console andando', q1 > q0, q0 + ' → ' + q1);
  ok('o save funciona', (await le(VEZES))[0] === Number(process.env.VEZES || 1) && (await le(16))[0] === 0, (await le(VEZES))[0] + ' ' + (await le(16))[0]);

  if (MODO === 'pausado') { ok('pausa e esconde', (await ack('pause')) === 'ack' && (await ack('hide')) === 'ack'); await sleep(800); ok('sai pausado', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('saiu sem erro', saiu === '0,', saiu); return fim(); }
  if (MODO === 'correndo') { const t = Date.now(); ok('sai com o jogo rodando', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu + ' ' + (Date.now() - t) + ' ms'); ok('saiu sem erro', saiu === '0,', saiu); return fim(); }
  if (MODO === 'reinicia') { for (let i = 0; i < 4; i++) { const a = (await le(QUADROS))[0]; const n = evs.length; ok('reinicia ' + (i + 1), (await ack('reset')) === 'ack'); await sleep(3000); ok('rodando de novo', await ate(async () => (await le(MARCA))[0] === 0x41525755 && (await le(VEZES))[0] === i + 2, 30000), (await le(VEZES))[0]); const b = (await le(QUADROS))[0]; await sleep(700); ok('e anda', (await le(QUADROS))[0] !== b, a + ' → ' + b); c = ponto('r' + i, 950, 406); ok('com imagem', c.startsWith('tv'), c); } await ack('stop'); ok('sai', await ate(() => saiu !== null, 20000), saiu); return fim(); }
  if (MODO === 'queda') { s.close(); ok('app caiu: o emulador fecha sozinho', await ate(() => saiu !== null, 20000), saiu); return fim(); }

  mouse(500, 300, 1); await sleep(800);
  const A = 0x8000, Y = 0x1000, B = 0x4000, ZL = 0x80, MAIS = 8, CIMA = 0x200, DIR = 0x400, bot = async () => (await le(BOTOES))[0] & 0xffff, esq = async () => le(LX, 2), dirA = async () => le(RX, 2), hex = v => v.toString(16);
  ok('nada apertado', (await bot()) === 0, hex(await bot())); { const a = await esq(); ok('alavanca no meio', a[0] === 0 && a[1] === 0, a.join()); }
  for (const [k, v, nome] of [['k', A, 'K é o A'], ['j', Y, 'J é o Y'], ['q', ZL, 'Q é o ZL'], ['Return', MAIS, 'Enter é o +'], ['Right', DIR, 'seta para a direita'], ['Up', CIMA, 'seta para cima']]) { const r = await segurando(k, bot); ok(nome, r === v, hex(r)); } ok('soltou', !(await bot()));
  { const a = await segurando('w', esq), b = await segurando('d', esq), d = await segurando('h', dirA); ok('W leva a alavanca para cima', a[1] > 950 && Math.abs(a[0]) < 30, a.join()); ok('D leva a alavanca para a direita', b[0] > 950 && Math.abs(b[1]) < 30, b.join()); ok('H leva a da direita para a direita', d[0] > 950 && Math.abs(d[1]) < 30, d.join()); }
  escreve(CONTROLES('P')); ok('troca as teclas na hora', (await ack('pads')) === 'ack'); ok('K não é mais o A', !(await segurando('k', bot))); ok('P agora é o A', (await segurando('p', bot)) === A);
  for (const [k, f] of [['Escape', e => e.ev === 'escape'], ['F3', e => e.key === 'F3'], ['F11', e => e.key === 'F11']]) { const n = evs.length; await segurando(k, () => 0); ok('tecla ' + k + ' chega ao app', await ate(() => evs.slice(n).find(f), 3000)); }
  // quem joga de longe: o celular é o jogador 1 (GamePad), e o amigo, o 2 (Pro Controller, que o console vê chegar)
  raw('input 1 4097 255 0 128 128'); await sleep(400); { const b = await bot(), a = await esq(); ok('de longe: B, ZL e alavanca na diagonal', b === (B | ZL) && a[0] > 600 && a[1] > 600, [hex(b), ...a].join()); } raw('input 1 off'); await sleep(300); ok('largou', !(await bot()));
  ok('o jogador 2 ainda não existe', (await le(PRO_TIPO))[0] === 0, (await le(PRO_TIPO))[0]); raw('input 2 256 255 128 128 128'); ok('o amigo aperta o A no controle 2', await ate(async () => ((await le(PRO))[0] & 0xffff) === 0x10, 8000), hex((await le(PRO))[0])); ok('é um Pro Controller', (await le(PRO_TIPO))[0] === 31, (await le(PRO_TIPO))[0]); ok('com a alavanca', (await le(14))[0] > 900, (await le(14))[0]); ok('sem mexer no 1', (await bot()) === 0); raw('input 2 off'); await sleep(400); ok('e larga', ((await le(PRO))[0] & 0xffff) === 0);
  for (const l of ['input 5 0 128 128 128 128', 'input 1 70000 128 128 128 128', 'input 1 0', 'input 2 nada']) { const x = await ack(l); ok('recusa ' + l, x.startsWith('error'), x); }

  // as duas telas
  ok('tela do GamePad', (await ack('set screen 1')) === 'ack'); await sleep(1200); c = ponto('2-gamepad', 950, 406); ok('aparece o GamePad', c.startsWith('gamepad'), c);
  mouse(500, 350); await sleep(200); { const t0 = await le(TOQUE, 3); ok('sem tocar', t0[0] === 0, t0.join()); botaoDoMouse(true); await sleep(400); const t = await le(TOQUE, 3), x = (t[1] - 92) * 854 / 3883, y = (4095 - 254 - t[2]) * 480 / 3694; c = ponto('2-toque', 500, 350); botaoDoMouse(false); await sleep(300); ok('o clique é um toque no lugar certo', t[0] === 1 && Math.abs(x - 427) < 12 && Math.abs(y - 240) < 12, [t[0], x, y].map(Math.round).join()); ok('e solta', (await le(TOQUE))[0] === 0); }
  { const n = evs.length; mouse(500, 350, 2); await sleep(600); ok('dois toques não viram tela cheia', !evs.slice(n).some(e => e.key === 'F11')); }
  { const area = () => evs.filter(e => e.ev === 'touch').slice(-1)[0], e = area(); ok('diz onde está a tela do GamePad', e && e.w > 9000 && e.h > 5000, JSON.stringify(e));
    raw('touch 250 750'); await sleep(400); let t = await le(TOQUE, 3); const onde = t => [(t[1] - 92) * 854 / 3883, (4095 - 254 - t[2]) * 480 / 3694]; let [x, y] = onde(t); ok('toque de quem está no celular', t[0] === 1 && Math.abs(x - 213) < 8 && Math.abs(y - 360) < 8, [t[0], x, y].map(Math.round).join());
    mouse(500, 350); await sleep(200); raw('touch 500 500'); await sleep(300); mouse(520, 200); await sleep(200); t = await le(TOQUE, 3); [x, y] = onde(t); ok('arrasta, e o mouse não atrapalha', t[0] === 1 && Math.abs(x - 427) < 8 && Math.abs(y - 240) < 8, [t[0], x, y].map(Math.round).join());
    raw('touch off'); await sleep(300); ok('e solta o toque', (await le(TOQUE))[0] === 0); for (const l of ['touch 2000 3', 'touch x 3']) { const r = await ack(l); ok('recusa ' + l, r.startsWith('error'), r); } }
  ok('GamePad no canto', (await ack('set screen 2')) === 'ack'); await sleep(1200); c = ponto('3-canto', 950, 600); { const t = veja('3-canto', 300, 577), e = veja('3-canto', 950, 440); ok('a TV e o GamePad no canto', c.startsWith('gamepad') && t.startsWith('tv') && e.startsWith('tv'), [c, t, e].join(' ')); const d = cor(path.join(SAIDA, '3-canto.png'), 994, 550), b = veja('3-canto', 850, 637); ok('sem sobras em volta dele', d[0] > 230 && d[1] > 230 && d[2] < 60 && b.startsWith('preto'), d.join() + ' ' + b); }
  mouse(853, 552); await sleep(200); botaoDoMouse(true); await sleep(400); { const t = await le(TOQUE, 3), x = (t[1] - 92) * 854 / 3883, y = (4095 - 254 - t[2]) * 480 / 3694; ok('toque no GamePad do canto', t[0] === 1 && Math.abs(x - 427) < 15 && Math.abs(y - 240) < 15, [t[0], x, y].map(Math.round).join()); } botaoDoMouse(false); await sleep(300);
  mouse(300, 300); await sleep(200); botaoDoMouse(true); await sleep(300); ok('clicar na TV não é toque', (await le(TOQUE))[0] === 0); botaoDoMouse(false); await sleep(600);
  ok('lado a lado', (await ack('set screen 3')) === 'ack'); await sleep(1200); c = ponto('4-lado', 589, 385); { const g = veja('4-lado', 981, 371), k = veja('4-lado', 300, 100); ok('as duas lado a lado', c.startsWith('tv') && g.startsWith('gamepad') && k.startsWith('preto'), [c, g, k].join(' ')); }
  { const n = evs.length; await segurando('t', () => 0); ok('o botão de trocar de tela avisa o app', await ate(() => evs.slice(n).find(e => e.ev === 'screen' && e.layout === 1), 3000)); const m = evs.length; await segurando('t', () => 0); ok('e volta', await ate(() => evs.slice(m).find(e => e.ev === 'screen' && e.layout === 0), 3000)); await sleep(800); c = ponto('5-tv', 950, 406); ok('de volta à TV', c.startsWith('tv'), c); const e = evs.filter(e => e.ev === 'touch').slice(-1)[0]; raw('touch 500 500'); await sleep(300); ok('sem o GamePad à vista não há toque', e && e.w === 0 && (await le(TOQUE))[0] === 0, JSON.stringify(e)); raw('touch off'); }

  // pausa
  for (let i = 0; i < 3; i++) { const n = evs.length; ok('pausa ' + (i + 1), (await ack('pause')) === 'ack' && await ate(() => evs.slice(n).find(e => e.state === 'paused'))); await sleep(200); const a = await le(QUADROS, 2); await sleep(800); const d = await le(QUADROS, 2); ok('parou mesmo', d[0] === a[0], a + ' ' + d); const m = evs.length; ok('continua ' + (i + 1), (await ack('resume')) === 'ack' && await ate(() => evs.slice(m).find(e => e.state === 'running'))); const f = await ate(async () => { const x = await le(QUADROS, 2); return x[0] > a[0] && x; }, 5000); ok('o relógio do console também tinha parado', f && f[1] - a[1] < 600, f && f[1] - a[1]); await sleep(300); }
  await ack('pause'); await sleep(700); c = ponto('6-pausado', 950, 406); ok('pausado: a imagem do jogo fica', c.startsWith('tv'), c);
  await ack('bounds 100 100 640 400'); await sleep(1500); c = ponto('6-pausado-menor', 708, 340); ok('muda de tamanho em pausa: a imagem acompanha', c.startsWith('tv') && veja('6-pausado-menor', 60, 600).startsWith('app'), c); await ack('set screen 1'); await sleep(900); c = ponto('6-pausado-gamepad', 708, 340); ok('troca de tela em pausa', c.startsWith('gamepad'), c); await ack('set screen 0'); await ack('bounds 0 60 1000 580'); await sleep(900); c = ponto('6-pausado-volta', 950, 406); ok('e volta', c.startsWith('tv'), c);
  ok('esconde', (await ack('hide')) === 'ack'); await sleep(900); c = ponto('7-escondido', 950, 406); ok('escondido: aparece o app', c.startsWith('app'), c);
  const fotos = () => { try { return fs.readdirSync(path.join(CASA, 'capturas')).filter(x => x.endsWith('.png')); } catch { return []; } }; ok('captura em pausa', (await ack('screenshot')) === 'ack' && fotos().length === 1, fotos().join()); { const t = nativeImage.createFromPath(path.join(CASA, 'capturas', fotos()[0] || 'x')).getSize(); ok('do tamanho da imagem do jogo', t.width === 1264 && t.height === 711, JSON.stringify(t)); }
  ok('volta', (await ack('show')) === 'ack' && (await ack('resume')) === 'ack'); await sleep(1500); c = ponto('8-volta', 950, 406); ok('o jogo voltou', c.startsWith('tv'), c);

  // som: no Linux, o que sai para o PulseAudio de mentira é gravado num arquivo (16 bits, dois canais)
  if (process.env.SOM) {
    const { SOM } = process.env, forca = async () => { await sleep(900); const de = fs.statSync(SOM).size; await sleep(900); const b = fs.readFileSync(SOM).subarray(de - de % 4); let m = 0; for (let i = 0; i + 1 < b.length; i += 2) m = Math.max(m, Math.abs(b.readInt16LE(i))); return b.length ? m : -1; };
    await ack('set volume 100'); const alto = await forca(); await ack('set volume 40'); const baixo = await forca(); await ack('set volume 0'); const mudo = await forca(); await ack('set volume 100'); await ack('pause'); const pausa = await forca(); await ack('resume'); const de_novo = await forca();
    ok('a nota toca', alto > 2000, alto); ok('volume 40 toca mais baixo', baixo > 50 && baixo < alto * 0.6, baixo); ok('volume 0 é mudo', mudo >= 0 && mudo < 50, mudo); ok('em pausa, silêncio', pausa < 50, pausa); ok('e volta a tocar', de_novo > 2000, de_novo);
  }
  // tamanho e ajustes
  ok('muda de tamanho', (await ack('bounds 100 100 640 400')) === 'ack'); await sleep(1500); c = ponto('9-tamanho', 708, 340); ok('jogo no lugar novo', c.startsWith('tv'), c); c = veja('9-tamanho', 60, 600); ok('app em volta', c.startsWith('app'), c); await ack('bounds 0 60 1000 580');
  for (const l of ['set volume_pad 50', 'set volume_pad 0', 'set filter 0', 'set filter 3', 'set filter 2', 'set filter 1', 'set vsync 1', 'set vsync 0', 'set cursor 0', 'set cursor 1', 'ping']) { const r = await ack(l); ok(l, r === 'ack', r); }
  await ack('bounds 0 60 700 580'); await sleep(1200); c = ponto('10-normal', 660, 90); ok('proporção certa: faixa preta', c.startsWith('preto'), c); await ack('set aspect 1'); await sleep(1200); c = ponto('10-esticado', 600, 110); ok('esticado: o jogo vai até a borda', c.startsWith('tv'), c); await ack('set aspect 0'); await ack('bounds 0 60 1000 580');
  const relogio = async v => { await ack('set speed ' + v); await sleep(500); const a = (await le(TEMPO))[0], t = Date.now(); await sleep(3000); return Math.round(((await le(TEMPO))[0] - a) / (Date.now() - t) * 100); };
  { const m = await relogio(50), r = await relogio(200), n = await relogio(100); ok('metade da velocidade', m > 42 && m < 58, m + '%'); ok('o dobro', r > 170 && r < 230, r + '%'); ok('volta ao normal', n > 88 && n < 112, n + '%'); }
  // os outros jeitos de segurar os controles
  for (const [m, tipo, nome] of [[1, 0, 'Wii Remote deitado'], [2, 1, 'Wii Remote com Nunchuk'], [0, 31, 'Pro Controller']]) { ok('controles ' + m, (await ack('set controls ' + m)) === 'ack'); raw('input 2 256 255 128 128 128'); await sleep(2500); const t = (await le(PRO_TIPO))[0]; ok('o jogador 2 tem o ' + nome, t === tipo, t + ' ' + hex((await le(PRO))[0])); raw('input 2 off'); await sleep(300); }
  // reiniciar: a memória do jogo começa de novo, e os ajustes do app continuam valendo
  await ack('set screen 1'); { const a = (await le(QUADROS))[0]; ok('reinicia', (await ack('reset')) === 'ack'); await sleep(3000); ok('começou de novo, com o save', await ate(async () => (await le(MARCA))[0] === 0x41525755 && (await le(VEZES))[0] === 2, 30000), (await le(VEZES))[0]); const b = (await le(QUADROS))[0]; ok('do zero', b < a, a + ' → ' + b); await sleep(1500); c = ponto('11-reinicio', 950, 406); ok('a tela escolhida continua', c.startsWith('gamepad'), c); await ack('set screen 0'); }
  for (const l of ['set screen 4', 'set volume 101', 'set nada 1', 'xyz', 'bounds a b c d', 'savestate 1', 'peek 00000000 4', 'peek 4ffffffc 8']) { const r = await ack(l); ok('recusa ' + l, r.startsWith('error'), r); }
  await sleep(600); let n = evs.length; mouse(500, 300, 2); ok('clique duplo na TV vale F11', await ate(() => evs.slice(n).find(e => e.key === 'F11'), 2500));
  ok('sai', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('despediu-se', evs.some(e => e.ev === 'bye')); ok('saiu sem erro', saiu === '0,', saiu);
  ok('a configuração da pessoa ficou igual', fs.readFileSync(INI, 'utf8') === dela && fs.readFileSync(PERFIL, 'utf8') === perfil); ok('o save está no lugar do Cemu comum', fs.existsSync(path.join(CASA, 'mlc01', 'usr', 'save', '00050000', '1ad7e570', 'user', 'common', 'vezes.bin')));
  fim();

  // aperta (ou solta) o botão esquerdo, onde o mouse está
  function botaoDoMouse(baixo) { return WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);'; [M.U]::mouse_event(${baixo ? 2 : 4},0,0,0,[UIntPtr]::Zero)`) : execFileSync('xdotool', [baixo ? 'mousedown' : 'mouseup', '1']); }
});
