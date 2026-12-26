// O PS2 compilado, com o modo integrado, dentro de uma janela do Electron, com o disco livre de teste/disco e a BIOS livre. Windows.
//   PCSX2 = pcsx2-qt.exe; SAIDA = pasta das fotos; COM_PLACA = 1 deixa o Electron usar a placa de vídeo; MODO = disco | queda | pausado
//   electron teste\janela.cjs
'use strict';
const { app, BrowserWindow, nativeImage } = require('electron'), { spawn, execFileSync } = require('child_process'), fs = require('fs'), path = require('path'), net = require('net'), os = require('os'), crypto = require('crypto');
const { disco, dados, SITUACAO, CAMPOS, situacao, pronto: comecou } = require('./disco/disco.cjs');
// o lado do app no canal: uma conexão só, e a primeira linha tem de ser o "hello" com a senha certa
function createSession({ onEvent, onClose }) {
  const token = crypto.randomBytes(24).toString('hex'), address = `\\\\.\\pipe\\advanceretro-${crypto.randomUUID()}`; let sock = null, pronto = false, oi; const ready = new Promise(r => { oi = r; });
  const srv = net.createServer(s => {
    if (sock) return s.destroy(); sock = s; s.setEncoding('utf8'); let b = '';
    s.on('data', d => { b += d; let i; while ((i = b.indexOf('\n')) >= 0) { const e = JSON.parse(b.slice(0, i)); b = b.slice(i + 1); if (pronto) onEvent(e); else if (e.ev === 'hello' && e.token === token) { pronto = true; delete e.token; oi(e); } else s.destroy(); } });
    s.on('error', () => {}); s.on('close', () => { pronto = false; onClose('desconectou'); });
  }); srv.listen(address);
  return { address, token, ready, raw: l => { if (pronto) sock.write(l + '\n'); }, close: () => { if (sock) sock.destroy(); srv.close(); } };
}
const EXE = path.resolve(process.env.PCSX2), CASA = path.dirname(EXE), MODO = process.env.MODO || 'disco', SAIDA = path.resolve(process.env.SAIDA || 'saida'); fs.mkdirSync(SAIDA, { recursive: true });
const sleep = ms => new Promise(r => setTimeout(r, ms)), ps = c => execFileSync('powershell', ['-NoProfile', '-Command', c], { timeout: 60000 });
const foto = n => { const arq = path.join(SAIDA, n + '.png'); try { ps(`Add-Type -AssemblyName System.Windows.Forms,System.Drawing; $b=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object System.Drawing.Bitmap $b.Width,$b.Height; [System.Drawing.Graphics]::FromImage($i).CopyFromScreen(0,0,0,0,$i.Size); $i.Save('${arq}')`); } catch { console.log('    sem foto', n); } return arq; };
// quantas cores diferentes há no lugar do jogo: o "app" é de uma cor só, e o jogo de teste mostra oito barras
const cores = arq => { const i = nativeImage.createFromPath(arq), L = i.getSize().width; if (!L) return 0; const b = i.toBitmap(), c = new Set(); for (let y = 100; y < 600; y += 7) for (let x = 130; x < 870; x += 7) { const k = (y * L + x) * 4; c.add((b[k] >> 5) << 6 | (b[k + 1] >> 5) << 3 | b[k + 2] >> 5); } return c.size; };
const evs = []; let ruins = 0; const ok = (n, c, i = '') => { if (!c) ruins++; console.log((c ? 'OK    ' : 'FALHA ') + n + (i !== '' && i != null ? ' :: ' + i : '')); return !!c; };
const ate = async (f, ms = 8000) => { const t = Date.now(); while (Date.now() - t < ms) { const r = await f(); if (r) return r; await sleep(100); } return null; };
if (!process.env.COM_PLACA) app.disableHardwareAcceleration(); const T0 = Date.now(); setInterval(() => console.log(`    ${Math.round((Date.now() - T0) / 1000)} s, ${evs.length} avisos`), 15000); process.on('unhandledRejection', e => { console.log('FALHA', e && e.stack || e); app.exit(1); });

app.whenReady().then(async () => {
  fs.mkdirSync(path.join(CASA, 'inis'), { recursive: true }); fs.mkdirSync(path.join(CASA, 'bios'), { recursive: true }); fs.writeFileSync(path.join(CASA, 'portable.ini'), '');
  fs.copyFileSync(path.join(__dirname, 'PCSX2.ini'), path.join(CASA, 'inis', 'PCSX2.ini')); fs.copyFileSync(path.join(__dirname, 'OpenPS2BIOS.bin'), path.join(CASA, 'bios', 'OpenPS2BIOS.bin'));
  const jogo = path.join(SAIDA, 'Disco de teste.iso'); fs.writeFileSync(jogo, await disco());
  const w = new BrowserWindow({ x: 0, y: 0, width: 1000, height: 700, frame: false }); await w.loadURL('data:text/html,<body style="background:%23707070">Barra do app</body>');
  const s = createSession({ onEvent: e => { evs.push(e); if (!['perf', 'ack', 'mem'].includes(e.ev)) console.log('   ', JSON.stringify(e)); }, onClose: r => console.log('    canal fechou', r) });
  const p = spawn(EXE, ['--ar-ipc', s.address, '--ar-parent', w.getNativeWindowHandle().readBigUInt64LE(0).toString(), '--', jogo], { cwd: CASA, env: { ...process.env, AR_IPC_TOKEN: s.token }, stdio: 'ignore' });
  let saiu = null; p.on('exit', c => { saiu = String(c); console.log('    saiu', saiu); });
  const fim = () => { if (saiu === null) p.kill(); const l = path.join(CASA, 'logs', 'emulog.txt'); if (fs.existsSync(l)) { fs.copyFileSync(l, path.join(SAIDA, 'emulog.txt')); if (ruins) console.log(fs.readFileSync(l, 'utf8').split(/\r?\n/).slice(-40).join('\n')); } fs.rmSync(jogo, { force: true }); console.log(ruins + ' falhas'); app.exit(ruins ? 1 : 0); };
  const ack = async l => { const n = evs.length, c = l.split(' ')[0]; s.raw(l); const r = await ate(() => evs.slice(n).find(e => (e.ev === 'ack' || e.ev === 'error') && e.cmd === c)); return r ? r.ev : 'nada'; };
  // o jogo de teste deixa a situação dele na memória: 16 bytes por vez
  const le = async () => { let hex = ''; for (let i = 0; i < CAMPOS.length; i += 4) { const a = (SITUACAO + i * 4).toString(16).padStart(8, '0'), k = evs.length; s.raw(`peek ${a} 16`); const r = await ate(() => evs.slice(k).find(e => e.ev === 'mem' && e.addr === a), 4000); hex += r ? r.hex : 'ff'.repeat(16); } return situacao(hex); };
  const h = await Promise.race([s.ready, sleep(90000).then(() => 'tempo')]); if (!ok('hello, com o protocolo 6', h && h.emu === 'pcsx2' && h.proto === 6 && h.embedded, JSON.stringify(h))) return fim();
  await ack('bounds 0 60 1000 600'); if (!ok('jogo rodando', await ate(() => evs.find(e => e.ev === 'state' && e.state === 'running'), 90000))) return fim(); await ack('show');
  let u; if (!ok('o disco abre com a BIOS livre e carrega tudo', await ate(async () => { u = await le(); return comecou(u); }, 90000), JSON.stringify(u))) { foto('nao-abriu'); return fim(); }
  ok('o arquivo grande do disco chega inteiro', u.disco === dados().soma); await sleep(1500); { const c = cores(foto('1-jogo')); ok('a imagem está na janela', c >= 6, c + ' cores'); }
  if (MODO === 'queda') { s.close(); ok('app caiu: o emulador fecha sozinho', await ate(() => saiu !== null, 25000), saiu); return fim(); }
  if (MODO === 'pausado') { await ack('pause'); await ack('hide'); await sleep(800); ok('sai pausado', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 25000), saiu); ok('saiu sem erro', saiu === '0', saiu); return fim(); }
  // jogar de longe: o celular é o jogador 1, e o amigo, o 2. ✕ é o bit 0 no canal e 0x4000 no console
  s.raw('input 1 1 128 128 128 128'); ok('de longe: ✕ no controle 1', await ate(async () => (u = await le()).botoes1 === 0x4000, 5000), u.botoes1.toString(16)); ok('sem mexer no 2', u.botoes2 === 0 || u.botoes2 === 0xffffffff, u.botoes2.toString(16)); s.raw('input 1 0 128 128 128 128'); ok('largou', await ate(async () => (await le()).botoes1 === 0, 5000));
  s.raw('input 2 1 128 128 128 128'); ok('de longe: ✕ no controle 2', await ate(async () => (u = await le()).botoes2 === 0x4000, 5000), u.botoes2.toString(16)); ok('sem mexer no 1', u.botoes1 === 0); s.raw('input 2 off'); ok('saiu', await ate(async () => (await le()).botoes2 !== 0x4000, 5000));
  { const a = (await le()).alavancas1; s.raw('input 1 0 255 0 128 128'); ok('de longe: a alavanca', await ate(async () => (u = await le()).alavancas1 !== a, 5000), a.toString(16) + ' → ' + u.alavancas1.toString(16)); s.raw('input 1 off'); ok('volta ao meio', await ate(async () => (u = await le()).alavancas1 === a, 5000), u.alavancas1.toString(16)); }
  for (const l of ['input 3 0 128 128 128 128', 'input 1 70000 128 128 128 128', 'input 1 0', 'savestate 11', 'set nada 1']) ok('recusa ' + l, (await ack(l)) === 'error');
  ok('pausa', (await ack('pause')) === 'ack'); await sleep(800); const q = (await le()).quadros; await sleep(700); ok('parou mesmo', (await le()).quadros === q);
  { const n = evs.length; ok('salva o estado', (await ack('savestate 1')) === 'ack'); await sleep(2500); await ack('resume'); await sleep(1500); const d = (await le()).quadros; await ack('loadstate 1'); await sleep(2000); const v = (await le()).quadros; ok('o estado volta no tempo', d > q && v < d + 200, `${q} ${d} ${v}`); void n; }
  await ack('hide'); await sleep(1200); { const c = cores(foto('2-escondido')); ok('escondido: aparece o app', c <= 2, c + ' cores'); } await ack('show');
  for (const l of ['set volume 30', 'set scale 2', 'set scale 1', 'set speed 200', 'set speed 100', 'set aspect 1', 'set aspect 0', 'set shader 1', 'set shader 0', 'set cursor 0', 'set cursor 1', 'ping']) ok(l, (await ack(l)) === 'ack');
  { const a = (await le()).quadros; ok('reinicia', (await ack('reset')) === 'ack'); ok('começa de novo', await ate(async () => { u = await le(); return comecou(u) && u.quadros < a + 600; }, 60000), a + ' → ' + u.quadros); }
  ok('sai', (await ack('stop')) === 'ack' && await ate(() => saiu !== null, 25000), saiu); ok('saiu sem erro', saiu === '0', saiu); fim();
});
