// Monta o disco do jogo de teste do PS2 (jogo.c, desta pasta): o jogo, os módulos do PS2SDK e um arquivo de 1 MB para ler.
//   node teste/disco/disco.cjs <arquivo.iso>
'use strict';
const fs = require('fs'), path = require('path');
const SITUACAO = 0x01f00000;
const CAMPOS = ['quadros', 'etapa', 'botoes1', 'alavancas1', 'botoes2', 'valor', 'lido', 'salvando', 'salvos', 'cartao', 'som', 'tocado', 'disco', 'marca', 'inteiro'];
const PRONTO = 7; // etapa em que o jogo já carregou tudo
// 1 MB de números sempre iguais; a soma é a mesma conta do jogo (soma × 31 + número)
function dados() {
  const b = Buffer.alloc(1 << 20); let x = 0x12345678, soma = 0;
  for (let i = 0; i < b.length; i += 4) { x = (Math.imul(x, 1664525) + 1013904223) >>> 0; b.writeUInt32LE(x, i); soma = (Math.imul(soma, 31) + x) >>> 0; }
  return { b, soma };
}
async function disco() {
  const { makeIso } = await import('../iso.mjs');
  const le = n => fs.readFileSync(path.join(__dirname, n)), arqs = { 'SYSTEM.CNF': 'BOOT2 = cdrom0:\\ARTE_001.02;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n', 'ARTE_001.02': le('jogo.elf') };
  for (const m of ['SIO2MAN', 'PADMAN', 'MCMAN', 'MCSERV', 'LIBSD', 'AUDSRV']) arqs[m + '.IRX'] = le(m + '.IRX');
  arqs['DADOS.BIN'] = dados().b;
  return makeIso(arqs);
}
// roda dentro da tela do app: pede ao emulador os números que o jogo deixa na memória (16 bytes por vez)
async function naTela([base, n]) {
  if (!window.__mem) { window.__mem = {}; api.onEmbed(ev => { const f = ev.ev === 'mem' && __mem[ev.addr]; if (f) { delete __mem[ev.addr]; f(ev.hex); } }); }
  let o = '';
  for (let i = 0; i < n; i += 4) o += await new Promise(r => {
    const a = (base + i * 4).toString(16).padStart(8, '0'), t = setTimeout(() => r('ff'.repeat(16)), 4000);
    __mem[a] = x => { clearTimeout(t); r(x); }; api.embedCmd({ type: 'peek', addr: a, len: 16 });
  });
  return o;
}
const situacao = hex => { const b = Buffer.from(hex, 'hex'); return Object.fromEntries(CAMPOS.map((c, i) => [c, b.readUInt32LE(i * 4)])); };
const pronto = x => x.marca === 0x45545241 && x.etapa === PRONTO && x.quadros > 90;
module.exports = { disco, dados, SITUACAO, CAMPOS, PRONTO, SERIAL: 'ARTE-00102', naTela, situacao, pronto };
if (require.main === module) disco().then(b => { fs.writeFileSync(process.argv[2], b); console.log(`${process.argv[2]} ${b.length} bytes; soma do DADOS.BIN ${dados().soma.toString(16)}`); });
