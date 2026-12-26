// O emulador compilado, com o modo integrado, dentro de uma janela do Electron. O "jogo" é o programa livre desta pasta (teste.c).
//   XENIA = o programa compilado; JOGO = o teste.xex; SAIDA = pasta das fotos
//   MODO = jogo | pausado | correndo | queda | estragado
// Linux: xvfb-run -a -s "-screen 0 1000x640x24" electron --no-sandbox teste/janela.cjs (pede imagemagick e xdotool). Windows: electron teste\janela.cjs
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
const { XENIA } = process.env, MODO = process.env.MODO || 'jogo', SAIDA = process.env.SAIDA || path.join(os.tmpdir(), 'ar-x360'), CASA = path.join(SAIDA, 'dados'), JOGO = process.env.JOGO || path.join(__dirname, 'teste.xex');
const sleep = ms => new Promise(r => setTimeout(r, ms)), ps = c => execFileSync('powershell', ['-NoProfile', '-Command', c], { timeout: 60000 });
const foto = n => {
  const arq = path.join(SAIDA, n + '.png');
  if (!WIN) { execFileSync('import', ['-window', 'root', arq]); return arq; }
  try { ps(`Add-Type -AssemblyName System.Windows.Forms,System.Drawing; $b=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object System.Drawing.Bitmap $b.Width,$b.Height; [System.Drawing.Graphics]::FromImage($i).CopyFromScreen(0,0,0,0,$i.Size); $i.Save('${arq}')`); } catch { console.log('    sem foto', n); }
  return arq;
};
function cor(arq, x, y) { const i = nativeImage.createFromPath(arq), L = i.getSize().width; if (!L) return [0, 0, 0]; const b = i.toBitmap(), k = (y * L + x) * 4; return [b[k + 2], b[k + 1], b[k]]; }
const perto = (c, x, f = 14) => c.every((v, i) => Math.abs(v - x[i]) < f), FUNDO = [16, 30, 24], VERDE = [52, 210, 123], AZUL = [75, 139, 255], ACESO = [63, 191, 79], APAGADO = [36, 56, 46];
const nomeCor = c => (perto(c, FUNDO) ? 'fundo' : perto(c, VERDE) ? 'jogador1' : perto(c, AZUL) ? 'jogador2' : perto(c, ACESO) ? 'aceso' : perto(c, APAGADO) ? 'apagado' : perto(c, [112, 112, 112]) ? 'app' : c[0] + c[1] + c[2] < 24 ? 'preto' : 'outra') + ` (${c.join()})`;
const evs = []; let ruins = 0; const ok = (n, c, i = '') => { if (!c) ruins++; console.log((c ? 'OK    ' : 'FALHA ') + n + (i !== '' && i !== null && i !== undefined ? ' :: ' + i : '')); };
const ate = async (f, ms = 8000) => { const t = Date.now(); while (Date.now() - t < ms) { const r = await f(); if (r) return r; await sleep(100); } return null; };
if (!process.env.COM_PLACA) app.disableHardwareAcceleration();
process.on('unhandledRejection', e => { console.log('FALHA', e && e.stack || e); app.exit(1); });

const CONTROLES = (x = 'K', portas = 1) => ['# teste', `portas\t${portas}`, `x360\t1\tA\tkey:${x}\tpad:S\tlonge:0`, 'x360\t1\tB\tkey:L\tpad:E\tlonge:8', 'x360\t1\tX\tkey:J\tpad:W\tlonge:1', 'x360\t1\tY\tkey:I\tpad:N\tlonge:9', 'x360\t1\tStart\tkey:Return\tpad:Start\tlonge:3',
  'x360\t1\tBack\tkey:Backspace\tpad:Back\tlonge:2', 'x360\t1\tLB\tkey:Q\tpad:LB\tlonge:10', 'x360\t1\tRB\tkey:E\tpad:RB\tlonge:11', 'x360\t1\tLT\tkey:1\tpad:LT\tlonge:12', 'x360\t1\tRT\tkey:3\tpad:RT\tlonge:13', 'x360\t1\tUp\tkey:Up\tpad:Up\tlonge:4', 'x360\t1\tRight\tkey:Right\tpad:Right\tlonge:7',
  ...['Up\tkey:W\tpad:LY+\tlonge:LY+', 'Down\tkey:S\tpad:LY-\tlonge:LY-', 'Left\tkey:A\tpad:LX-\tlonge:LX-', 'Right\tkey:D\tpad:LX+\tlonge:LX+'].map(l => 'x360\t1\tLStick/' + l), 'x360\t2\tA\tpad:S\tlonge:0', 'x360\t2\tLStick/Right\tpad:LX+\tlonge:LX+', 'x360\t1\tNada\tkey:1', 'x360\t1\tA\tkey:Inventada', 'x360\t9\tA\tkey:K', 'lixo', ''].join('\n');

app.whenReady().then(async () => {
  fs.mkdirSync(SAIDA, { recursive: true }); if (!process.env.GUARDA) fs.rmSync(CASA, { recursive: true, force: true }); fs.mkdirSync(CASA, { recursive: true });
  const BOT = path.join(SAIDA, 'controles.txt'), escreve = t => fs.writeFileSync(BOT, t); escreve(CONTROLES());
  const w = new BrowserWindow({ x: 0, y: 0, width: 1000, height: 640, frame: false }); await w.loadURL('data:text/html,<body style="background:%23707070;color:white;font:20px sans-serif">Barra do app</body>');
  const s = createSession({ onEvent: e => { evs.push(e); if (e.ev !== 'perf' && e.ev !== 'ack' && e.ev !== 'mem') console.log('   ', JSON.stringify(e)); }, onClose: r => console.log('    canal fechou', r) });
  const parent = w.getNativeWindowHandle().readUInt32LE(0); console.log('janela', parent, s.address);
  let jogo = JOGO; if (MODO === 'estragado') { jogo = path.join(SAIDA, 'estragado.xex'); fs.writeFileSync(jogo, crypto.randomBytes(500000)); }
  const p = spawn(XENIA, ['--ar_ipc=' + s.address, '--ar_parent=' + parent, '--ar_controles=' + BOT, '--ar_idioma=pt', '--storage_root=' + CASA, '--discord=false', '--log_file=' + path.join(SAIDA, 'xenia.log'), ...(process.env.MAIS || '').split(' ').filter(Boolean), jogo],
    { cwd: path.dirname(XENIA), env: { ...process.env, AR_IPC_TOKEN: s.token }, windowsHide: true, stdio: ['ignore', fs.openSync(path.join(SAIDA, 'saida.txt'), 'w'), fs.openSync(path.join(SAIDA, 'erros.txt'), 'w')] });
  let saiu = null; p.on('exit', (c, g) => { saiu = [c, g].join(); console.log('    saiu', saiu); });
  const raw = l => s.raw(l), ack = async l => { const n = evs.length; raw(l); const c = l.split(' ')[0]; const r = await ate(() => evs.slice(n).find(e => (e.ev === 'ack' || e.ev === 'error') && e.cmd === c)); return r ? r.ev + (r.message ? ':' + r.message : '') : 'nada'; };
  const fim = () => { if (saiu === null) p.kill('SIGKILL'); console.log(ruins + ' falhas'); app.exit(ruins ? 1 : 0); };
  const h = await Promise.race([s.ready, sleep(60000).then(() => 'tempo')]); ok('hello', h && h.emu === 'xenia' && h.proto === 1 && h.embedded, JSON.stringify(h));
  if (MODO === 'estragado') { ok('arquivo que não é jogo: o motivo chega ao app', await ate(() => evs.find(e => e.ev === 'error' && e.cmd === 'aviso' && /não abriu/.test(e.message)), 60000)); ok('e o programa fecha', await ate(() => saiu !== null, 20000), saiu); return fim(); }

  // o programa de teste deixa o que recebeu nesta parte da memória
  const PLACAR = Number(process.env.PLACAR), le = async (i, n = 1) => { const a = (PLACAR + i * 4).toString(16).padStart(8, '0'), k = evs.length; raw(`peek ${a} ${n * 4}`); const r = await ate(() => evs.slice(k).find(e => e.ev === 'mem' && e.addr === a), 3000); return r ? r.hex.match(/.{8}/g).map(x => parseInt(x, 16)) : Array(n).fill(-1); };
  const VK = { Escape: 27, e: 69, BackSpace: 8, F3: 114, F11: 122, k: 75, q: 81, j: 74, w: 87, d: 68, Return: 13, Right: 39, Up: 38, p: 80 };
  const teclaBaixo = (k, baixo) => WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern void keybd_event(byte v, byte s, uint f, UIntPtr e); [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint c, uint t);'; $s=[byte][M.U]::MapVirtualKey(${VK[k]},0); [M.U]::keybd_event(${VK[k]},$s,${(k === 'Right' || k === 'Up' ? 1 : 0) + (baixo ? 0 : 2)},[UIntPtr]::Zero)`) : execFileSync('xdotool', [baixo ? 'keydown' : 'keyup', k]);
  const segurando = async (k, durante) => { teclaBaixo(k, true); await sleep(400); const r = await durante(); teclaBaixo(k, false); await sleep(300); return r; };
  const mouse = (x, y, clique = 0) => (WIN ? ps(`Add-Type -Name U -Namespace M -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);'; [M.U]::SetCursorPos(${x},${y}); ${Array(clique).fill('[M.U]::mouse_event(2,0,0,0,[UIntPtr]::Zero); [M.U]::mouse_event(4,0,0,0,[UIntPtr]::Zero);').join(' Start-Sleep -Milliseconds 90; ')}`)
    : execFileSync('xdotool', ['mousemove', String(x), String(y), ...(clique ? ['click', '--repeat', String(clique), '--delay', '80', '1'] : [])]));
  const ponto = (n, x, y) => nomeCor(cor(foto(n), x, y)), veja = (n, x, y) => nomeCor(cor(path.join(SAIDA, n + '.png'), x, y));

  ok('bounds', (await ack('bounds 0 60 1000 562')) === 'ack'); for (const l of ['set aspect 0', 'set filter 0', 'set aa 0', 'set volume 80']) ok(l, (await ack(l)) === 'ack');
  ok('jogo rodando', await ate(() => evs.find(e => e.ev === 'state' && e.state === 'running'), 90000));
  ok('quadros', await ate(() => evs.find(e => e.ev === 'perf' && e.fps > 1), 60000), JSON.stringify(evs.filter(e => e.ev === 'perf').slice(-1)[0])); await ack('show'); await sleep(1500);
  let c = ponto('1-jogo', 500, 500); ok('imagem do jogo na janela', c.startsWith('fundo'), c); c = veja('1-jogo', 500, 30); ok('a barra do app continua à vista', c.startsWith('app'), c); c = veja('1-jogo', 269, 329); ok('o quadrado do jogador 1', c.startsWith('jogador1'), c); c = veja('1-jogo', 738, 329); ok('sem jogador 2 ainda', c.startsWith('fundo'), c);
  ok('código do jogo', evs.some(e => e.ev === 'state' && e.game === '41520001'), JSON.stringify(evs.filter(e => e.game).slice(-1))); ok('o programa de teste roda', (await le(0))[0] === 0x41523336, (await le(0))[0].toString(16));
  const q0 = (await le(1))[0]; await sleep(1000); const q1 = (await le(1))[0]; ok('quadros do console andando', q1 > q0, q0 + ' → ' + q1);

  if (MODO === 'pausado') { ok('pausa e esconde', (await ack('pause')) === 'ack' && (await ack('hide')) === 'ack'); await sleep(800); ok('sai pausado', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('saiu sem erro', saiu === '0,', saiu); return fim(); }
  if (MODO === 'correndo') { const t = Date.now(); ok('sai com o jogo rodando', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu + ' ' + (Date.now() - t) + ' ms'); ok('saiu sem erro', saiu === '0,', saiu); return fim(); }
  if (MODO === 'queda') { s.close(); ok('app caiu: o emulador fecha sozinho', await ate(() => saiu !== null, 20000), saiu); return fim(); }
  if (MODO === 'sozinho') { await segurando('e', async () => segurando('BackSpace', () => 0)); ok('o jogo que termina sozinho fecha o emulador', await ate(() => saiu !== null, 20000), saiu); ok('e avisa', evs.some(e => e.state === 'stopping')); return fim(); }

  mouse(500, 500, 1); await sleep(800); const bot = async () => (await le(2))[0], hex = v => v.toString(16); ok('nada apertado', (await bot()) === 0, hex(await bot()));
  for (const [k, v, nome] of [['k', 0x1000, 'K é o A'], ['j', 0x4000, 'J é o X'], ['q', 0x100, 'Q é o LB'], ['Return', 0x10, 'Enter é o Start'], ['Right', 8, 'seta para a direita'], ['Up', 1, 'seta para cima']]) { const r = await segurando(k, bot); ok(nome, r === v, hex(r)); } ok('soltou', !(await bot()));
  { const x = await segurando('k', async () => nomeCor(cor(foto('2-a'), 63, 124))); ok('o botão A acende na tela', x.startsWith('aceso'), x); c = ponto('2-solto', 63, 124); ok('e apaga', c.startsWith('apagado'), c); }
  escreve(CONTROLES('P')); ok('troca as teclas na hora', (await ack('pads')) === 'ack'); ok('K não é mais o A', !(await segurando('k', bot))); ok('P agora é o A', (await segurando('p', bot)) === 0x1000);
  for (const [k, f] of [['Escape', e => e.ev === 'escape'], ['F3', e => e.key === 'F3'], ['F11', e => e.key === 'F11']]) { const n = evs.length; await segurando(k, () => 0); ok('tecla ' + k + ' chega ao app', await ate(() => evs.slice(n).find(f), 3000)); }
  raw('input 1 4097 128 128 128 128'); await sleep(400); { const b = await bot(); ok('de longe: A e LT no jogador 1', b === 0x1000, hex(b)); } raw('input 1 off'); await sleep(300); ok('largou', !(await bot()));
  raw('input 2 1 128 128 128 128'); ok('o amigo aperta o A no controle 2', await ate(async () => (await le(3))[0] === 0x1000, 8000), hex((await le(3))[0])); ok('sem mexer no 1', (await bot()) === 0); await sleep(300); c = ponto('3-dois', 738, 329); ok('o quadrado do amigo apareceu', c.startsWith('jogador2'), c); raw('input 2 0 255 128 128 128'); await sleep(1500); raw('input 2 0 128 128 128 128'); await sleep(300); c = ponto('3-andou', 960, 329); ok('e andou com a alavanca', c.startsWith('jogador2'), c); raw('input 2 off'); await sleep(500); c = ponto('3-saiu', 960, 329); ok('e saiu', c.startsWith('fundo'), c);
  for (const l of ['input 5 0 128 128 128 128', 'input 1 70000 128 128 128 128', 'input 1 0', 'input 2 nada']) { const x = await ack(l); ok('recusa ' + l, x.startsWith('error'), x); }

  // pausa
  for (let i = 0; i < 6; i++) { const n = evs.length; ok('pausa ' + (i + 1), (await ack('pause')) === 'ack' && await ate(() => evs.slice(n).find(e => e.state === 'paused'))); await sleep(500); const a = (await le(1))[0]; await sleep(700); const d = (await le(1))[0]; ok('parou mesmo', d === a, a + ' ' + d); const m = evs.length; ok('continua ' + (i + 1), (await ack('resume')) === 'ack' && await ate(() => evs.slice(m).find(e => e.state === 'running'))); ok('e anda', await ate(async () => (await le(1))[0] > a + 2, 5000), (await le(1))[0]); await sleep(300); }
  for (let i = 0; i < 20; i++) { raw('pause'); await sleep(i * 3); raw('resume'); } { const a = (await le(1))[0]; ok('vinte pausas seguidas não travam', await ate(async () => (await le(1))[0] > a + 5, 8000), a + ' → ' + (await le(1))[0]); }
  await ack('pause'); await sleep(700); c = ponto('6-pausado', 500, 500); ok('pausado: a imagem do jogo fica', c.startsWith('fundo'), c); await ack('bounds 100 100 640 360'); await sleep(1500); c = ponto('6-pausado-menor', 600, 400); ok('muda de tamanho em pausa: a imagem acompanha', c.startsWith('fundo') && veja('6-pausado-menor', 60, 600).startsWith('app'), c); await ack('bounds 0 60 1000 562'); await sleep(900); c = ponto('6-pausado-volta', 950, 500); ok('e volta', c.startsWith('fundo'), c);
  ok('esconde', (await ack('hide')) === 'ack'); await sleep(900); c = ponto('7-escondido', 500, 500); ok('escondido: aparece o app', c.startsWith('app'), c);
  const fotos = () => { try { return fs.readdirSync(path.join(CASA, 'capturas')).filter(x => x.endsWith('.png')); } catch { return []; } }; ok('captura em pausa', (await ack('screenshot')) === 'ack' && fotos().length === 1, fotos().join()); { const t = nativeImage.createFromPath(path.join(CASA, 'capturas', fotos()[0] || 'x')).getSize(); ok('do tamanho da imagem do jogo', t.width === 1280 && t.height === 720, JSON.stringify(t)); }
  ok('volta', (await ack('show')) === 'ack' && (await ack('resume')) === 'ack'); await sleep(1500); c = ponto('8-volta', 500, 500); ok('o jogo voltou', c.startsWith('fundo'), c);
  if (process.env.SOM) { const { SOM } = process.env, forca = async () => { await sleep(900); const de = fs.statSync(SOM).size; await sleep(900); const b = fs.readFileSync(SOM).subarray(de - de % 4); let m = 0; for (let i = 0; i + 3 < b.length; i += 4) m = Math.max(m, Math.round(Math.abs(b.readFloatLE(i)) * 32767)); return b.length ? m : -1; };
    raw('input 1 1 128 128 128 128'); await ack('set volume 100'); const alto = await forca(); await ack('set volume 40'); const baixo = await forca(); await ack('set volume 0'); const mudo = await forca(); await ack('set volume 100'); await ack('pause'); const pausa = await forca(); await ack('resume'); await sleep(300); raw('input 1 1 128 128 128 128'); const de_novo = await forca(); raw('input 1 off');
    ok('a nota toca', alto > 1000, alto); ok('volume 40 toca mais baixo', baixo > 50 && baixo < alto * 0.6, baixo); ok('volume 0 é mudo', mudo >= 0 && mudo < 50, mudo); ok('em pausa, silêncio', pausa < 50, pausa); ok('e volta a tocar', de_novo > 1000, de_novo); }
  // tamanho e ajustes
  for (const l of ['set filter 1', 'set filter 2', 'set filter 0', 'set aa 1', 'set aa 2', 'set aa 0', 'set vibration 0', 'set vibration 1', 'set cursor 0', 'set cursor 1', 'ping']) { const r = await ack(l); ok(l, r === 'ack', r); await sleep(200); } c = ponto('9-filtros', 500, 500); ok('a imagem continua certa', c.startsWith('fundo'), c);
  await ack('bounds 0 60 700 570'); await sleep(1200); c = ponto('10-normal', 660, 90); ok('proporção certa: faixa preta', c.startsWith('preto'), c); await ack('set aspect 1'); await sleep(1200); c = ponto('10-esticado', 690, 110); ok('esticado: o jogo vai até a borda', c.startsWith('fundo'), c); await ack('set aspect 0'); await ack('bounds 0 60 1000 562');
  const ritmo = async v => { await ack('set speed ' + v); await sleep(900); const a = (await le(1))[0], t = Date.now(); await sleep(2500); return Math.round(((await le(1))[0] - a) * 1000 / (Date.now() - t)); }; { const m = await ritmo(50), n = await ritmo(100); ok('metade da velocidade', m < n * 0.7, m + ' e ' + n + ' quadros por segundo'); }
  for (const l of ['set speed 1', 'set volume 101', 'set nada 1', 'xyz', 'bounds a b c d', 'savestate 1', 'peek 00000000 4', 'peek 8ffffffc 8']) { const r = await ack(l); ok('recusa ' + l, r.startsWith('error'), r); }
  await sleep(600); const n = evs.length; mouse(500, 500, 2); ok('clique duplo vale F11', await ate(() => evs.slice(n).find(e => e.key === 'F11'), 2500));
  ok('sai', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 20000), saiu); ok('despediu-se', evs.some(e => e.ev === 'bye')); ok('saiu sem erro', saiu === '0,', saiu); ok('criou o perfil do jogador', fs.existsSync(path.join(CASA, 'content')) && fs.readdirSync(path.join(CASA, 'content')).length > 0);
  fim();
});
