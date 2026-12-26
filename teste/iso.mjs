// Imagens de disco para os testes: um ISO9660 pequeno e completo, com os arquivos na raiz (setores de 2048 bytes).
// Os números saem nos dois formatos (little e big-endian), como num disco de verdade: a BIOS livre do PS2 confere.
// Conteúdo de cada arquivo: texto ou Buffer.
const S = 2048, RAIZ = 20;
const b32 = (b, o, v) => { b.writeUInt32LE(v, o); b.writeUInt32BE(v, o + 4); };
const b16 = (b, o, v) => { b.writeUInt16LE(v, o); b.writeUInt16BE(v, o + 2); };
// um registro da lista de arquivos; devolve o tamanho dele
function registro(b, o, id, setor, tam, pasta) {
  const len = 33 + id.length + (id.length % 2 === 0 ? 1 : 0);
  b[o] = len; b32(b, o + 2, setor); b32(b, o + 10, tam); b.set([126, 12, 22, 0, 0, 0, 0], o + 18); b[o + 25] = pasta ? 2 : 0; b16(b, o + 28, 1);
  b[o + 32] = id.length; b.write(id, o + 33, 'latin1');
  return len;
}
export function makeIso(files) {
  const names = Object.keys(files), dados = names.map(n => (Buffer.isBuffer(files[n]) ? files[n] : Buffer.from(files[n], 'latin1')));
  let setor = RAIZ + 1; const onde = dados.map(d => { const s = setor; setor += Math.max(1, Math.ceil(d.length / S)); return s; });
  const total = setor + 1, img = Buffer.alloc(total * S);
  // descrição do volume (setor 16), fim das descrições (17) e a lista de pastas, que só tem a raiz (18 e 19)
  const v = img.subarray(16 * S, 17 * S);
  v[0] = 1; v.write('CD001', 1, 'latin1'); v[6] = 1; v.write('PLAYSTATION'.padEnd(32), 8, 'latin1'); v.write('TESTE'.padEnd(32), 40, 'latin1');
  b32(v, 80, total); b16(v, 120, 1); b16(v, 124, 1); b16(v, 128, S); b32(v, 132, 10); v.writeUInt32LE(18, 140); v.writeUInt32BE(19, 148);
  registro(v, 156, '\x00', RAIZ, S, true); v.write('PLAYSTATION'.padEnd(128), 574, 'latin1'); v[881] = 1;
  img[17 * S] = 255; img.write('CD001', 17 * S + 1, 'latin1'); img[17 * S + 6] = 1;
  img[18 * S] = 1; img.writeUInt32LE(RAIZ, 18 * S + 2); img.writeUInt16LE(1, 18 * S + 6);
  img[19 * S] = 1; img.writeUInt32BE(RAIZ, 19 * S + 2); img.writeUInt16BE(1, 19 * S + 6);
  let off = RAIZ * S; const fim = off + S;
  off += registro(img, off, '\x00', RAIZ, S, true); off += registro(img, off, '\x01', RAIZ, S, true);
  names.forEach((n, i) => {
    if (off + 34 + n.length + 2 > fim) throw new Error('arquivos demais para um disco de teste');
    off += registro(img, off, n + ';1', onde[i], dados[i].length); dados[i].copy(img, onde[i] * S);
  });
  return img;
}
