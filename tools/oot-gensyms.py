#!/usr/bin/env python3
"""oot-gensyms.py: gera a lista de simbolos (enderecos fixos) para o ligador do ARM a partir do mapa que o proprio
decomp gerou no build.

uso: python3 oot-gensyms.py MAPA UNDEFINED_SYMS NOMES SAIDA.ld
  MAPA            oot/build/<versao>/oot-<versao>.map
  UNDEFINED_SYMS  oot/undefined_syms.txt
  NOMES           os simbolos que o ligador precisa: missing.txt (um por linha) ou um oot-syms.ld ja feito (de outra
                  versao: os mesmos nomes, os valores saem do mapa desta)
  SAIDA.ld        o oot-syms.ld desta versao (e SAIDA sem .ld + _notfound.txt: o que nao achou)

So servem enderecos de segmento (0x01..0x0F000000) e posicoes na ROM (< 0x10000000); os 0x80000000+ sao codigo e dados
do MIPS na RAM, que no ARM vem do executavel.
"""
import os
import re
import sys

mapf, undef, namesf, outld = sys.argv[1:5]

missing = set()
for l in open(namesf, errors="replace"):
    m = re.match(r"\s*(\w+)\s*=", l)
    if m:
        missing.add(m.group(1))
    elif l.strip() and not l.lstrip().startswith("/*"):
        missing.add(l.strip())
vals = {}

# 1) undefined_syms.txt: linhas "NOME = 0xVALOR;"
for l in open(undef, errors="replace"):
    m = re.match(r"\s*(\w+)\s*=\s*(0x[0-9a-fA-F]+|\d+)\s*;", l)
    if m and m.group(1) in missing:
        vals[m.group(1)] = int(m.group(2), 0)

# 2) mapa: "   0xENDERECO   nome"  ou  "   0xENDERECO   nome = expressao"
pat = re.compile(r"^\s+0x([0-9a-fA-F]+)\s+(\w+)\s*(=.*)?$")
ram = {}
for l in open(mapf, errors="replace"):
    m = pat.match(l)
    if not m:
        continue
    name = m.group(2)
    if name not in missing or name in vals or name in ram:
        continue
    addr = int(m.group(1), 16)
    if addr < 0x10000000:
        vals[name] = addr
    else:
        ram[name] = addr

with open(outld, "w") as f:
    f.write("/* gerado por tools/oot-gensyms.py de %s: nao editar */\n" % os.path.basename(mapf))
    for n in sorted(vals):
        f.write("%s = 0x%x;\n" % (n, vals[n]))

notfound = sorted(missing - set(vals))
with open(os.path.splitext(outld)[0] + "_notfound.txt", "w") as f:
    for n in notfound:
        f.write(n + (("   (mapa: 0x%x)" % ram[n]) if n in ram else "") + "\n")
print("oot-gensyms: %d simbolos pedidos, %d definidos em %s, %d nao achados" % (len(missing), len(vals), outld,
                                                                             len(notfound)))
