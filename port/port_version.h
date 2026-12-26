/*
 * port_version.h -- a versao da ROM americana para a qual este executavel foi compilado (tools/oot-build.sh,
 * VERSION=ntsc-1.1 ou ntsc-1.2 -> -DPORT_OOT_REV=1 ou 2).
 *
 * Cada versao tem os seus arquivos na pasta do jogo (o cartucho, o mapa de conversao e a receita dos dados mudam com
 * a ROM). O save (oot.sav), as opcoes e os pacotes de idioma sao os mesmos: o formato do save e igual nas duas, e os
 * pacotes guardam os indices dos arquivos na ordem da 1.1 (port_dma_idx converte).
 *
 * O executavel "oot" (1.1) e o que o atalho abre; se a pasta tem o cartucho ou a ROM da 1.2 e o executavel "oot12",
 * ele passa a vez (port_version_switch, port_main.c).
 */
#ifndef PORT_VERSION_H
#define PORT_VERSION_H

#ifndef PORT_OOT_REV
#define PORT_OOT_REV 1
#endif

#if PORT_OOT_REV == 2
#define PORT_ROM_NAME "USA 1.2"
#define PORT_CART_FILE "oot12.cart"
#define PORT_SWAPMAP_FILE "oot12_swapmap.bin"
#define PORT_RCP_FILE "oot12_dados.rcp"
#define PORT_EXE_FILE "oot12"
/* gIdentityMtx do codigo original do N64 (o endereco fixo que algumas salas usam: gfx_rsp.c) */
#define PORT_N64_IDENTITY_MTX 0x800FF3F0u /* (baseroms/ntsc-1.2/config.yml do decomp) */
#elif PORT_OOT_REV == 1
#define PORT_ROM_NAME "USA 1.1"
#define PORT_CART_FILE "oot.cart"
#define PORT_SWAPMAP_FILE "oot_swapmap.bin"
#define PORT_RCP_FILE "oot_dados.rcp"
#define PORT_EXE_FILE "oot"
#define PORT_N64_IDENTITY_MTX 0x800FEF70u /* (baseroms/ntsc-1.1/config.yml do decomp) */
#else
#error "PORT_OOT_REV: 1 (USA 1.1) ou 2 (USA 1.2)"
#endif

/* indice de um arquivo na dmadata na ordem da 1.1 -> o mesmo arquivo no cartucho desta versao (na 1.2 tres arquivos de
 * texto trocaram de lugar: message_texture_static, nes_font_static e jpn_message_data_static) */
static inline unsigned port_dma_idx(unsigned idx11) {
#if PORT_OOT_REV == 2
    switch (idx11) {
        case 19: return 21; /* jpn_message_data_static */
        case 20: return 19; /* message_texture_static */
        case 21: return 20; /* nes_font_static */
        default: return idx11;
    }
#else
    return idx11;
#endif
}

#endif
