/*
 * replay.c -- gravacao e repeticao de uma jogada, quadro a quadro do jogo, para testes de desempenho repetiveis
 * (a mesma ideia da gravacao .ir do DraStic e da do Majora's Mask no miyoo64).
 *
 * OOT_PAD_RECORD=arquivo grava, a cada quadro do jogo, os botoes que o jogo recebe (o Input do controle 1, depois do
 * padmgr.c, mais o botao do pulo manual e o SELECT+A, que o jogo le fora do controle). OOT_PAD_PLAY=arquivo entrega ao
 * jogo esses botoes no lugar dos do aparelho, quadro a quadro. Com qualquer um dos dois:
 *  - os numeros aleatorios do jogo comecam sempre do mesmo valor (z_play.c, Play_Init);
 *  - as leituras da ROM que o jogo pede "em segundo plano" (objetos, salas, ceu) terminam na hora (z_std_dma.c): sem
 *    isso, um objeto que chega um quadro depois faz um personagem aparecer um quadro depois, e a jogada se desvia;
 *  - a cada 100 quadros o log mostra o estado dos numeros aleatorios ([pad] quadro N rng X): gravacao e repeticoes
 *    devem dar as mesmas linhas (se uma linha mudar, a jogada se desviou ali).
 * Comecar sempre do mesmo lugar: test_warp no options.txt (o jogo abre direto numa entrada, com o save de teste).
 * OOT_PAD_MAX=N: a gravacao para sozinha em N quadros (padrao 1800 = 90 s) e o jogo fecha. Na repeticao, o jogo fecha
 * quando os quadros gravados acabam. Antes de fechar, uma linha [replay] resume o desempenho da jogada (tempos de
 * desenho, ritmo na tela, resolucao, CPU), medida do primeiro ao ultimo quadro da jogada.
 * OOT_PAD_SHOTS=q1,q2,...: na repeticao, pede uma captura (captura_NN.cap/png) nesses quadros do jogo.
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int port_pad_mode; /* 0 desligado, 1 gravando, 2 repetindo (port_replay_init, antes da thread dos botoes) */
/* com a gravacao ou a repeticao ligada, input_miyoo.c poe o pulo manual e o SELECT+A aqui, e so o quadro do jogo os
 * passa para port_input_jump / port_input_select_a (o jogo le os dois no meio do quadro) */
volatile int port_pad_live_jump, port_pad_live_select_a;

extern int port_input_jump, port_input_select_a; /* port_options.c */
void port_ss_quit_request(void);                 /* savestate.c */
void gfx_request_capture(void);                  /* gfx/gfx_hook.c */
unsigned int Port_RandPeek(void);                /* src/libc64/qrand.c (tools/oot-patch.py) */

#define REC_INPUT 24 /* sizeof(Input) do jogo: cur, prev, press, rel (OSContPad de 6 bytes cada) */
#define REC_SIZE 28  /* + pulo manual, SELECT+A, 2 de folga */
static const char k_magic[8] = { 'O', 'O', 'T', 'P', 'A', 'D', '1', 0 };

static FILE* g_rec;
static unsigned char* g_play;
static long g_playN, g_frame, g_max = 1800;
static unsigned char g_last[REC_SIZE];
static int g_done;
static long g_shots[16];
static int g_nShots;

/* ---------------------------------------------------------------- medidas da jogada */
#define DRAW_BINS 800 /* 0,25 ms cada: ate 200 ms */
static struct {
    int on;
    unsigned draws, over33, drawBins[DRAW_BINS];
    double drawSum, drawMax, cpuDrawSum;
    unsigned shown, gaps[5], late;
    double copySum;
    unsigned wHist[8]; /* 640, 608, 576, 544, 512, 480, 448, 416 e menos */
    double wSum;
    double t0, c0;
} g_st;

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}

static double proc_cpu_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}

/* gfx_hook.c: cada desenho (ms do desenho, largura da imagem 3D) */
void Port_RpDraw(double ms, int w) {
    int b;
    if (!g_st.on) {
        return;
    }
    g_st.draws++;
    g_st.drawSum += ms;
    if (ms > g_st.drawMax) {
        g_st.drawMax = ms;
    }
    if (ms > 33.4) {
        g_st.over33++;
    }
    b = (int)(ms * 4.0);
    g_st.drawBins[b < 0 ? 0 : b >= DRAW_BINS ? DRAW_BINS - 1 : b]++;
    g_st.wSum += w;
    b = w >= 640 ? 0 : (640 - w + 31) / 32;
    g_st.wHist[b > 7 ? 7 : b]++;
}

/* video_miyoo.c: cada imagem mostrada (vsyncs desde a anterior, imagens atrasadas, ms da copia para a tela) */
void Port_RpShown(unsigned gap, unsigned late, double copyMs) {
    if (!g_st.on) {
        return;
    }
    g_st.shown++;
    g_st.gaps[gap >= 4 ? 4 : gap]++;
    g_st.late += late;
    g_st.copySum += copyMs;
}

static double pct(double p) {
    unsigned want = (unsigned)(p * g_st.draws), acc = 0;
    int i;
    for (i = 0; i < DRAW_BINS; i++) {
        acc += g_st.drawBins[i];
        if (acc > want) {
            return (i + 0.5) / 4.0;
        }
    }
    return DRAW_BINS / 4.0;
}

static void summary(void) {
    const double wall = now_ms() - g_st.t0, cpu = proc_cpu_ms() - g_st.c0;
    const unsigned d = g_st.draws ? g_st.draws : 1, s = g_st.shown ? g_st.shown : 1;
    g_st.on = 0;
    fprintf(stderr,
            "[replay] %s: %ld quadros do jogo em %.1f s (%.2f quadros/s) | desenhos %u: media %.2f ms, p50 %.2f, p90 %.2f, "
            "p99 %.2f, pior %.1f, acima de 33,4 ms: %u | largura media %.0f (640: %u, 608: %u, 576: %u, 544: %u, 512: %u, "
            "480: %u, 448: %u, menos: %u) | na tela %u imagens (%.2f/s): 1 vsync %u, 2: %u, 3: %u, 4+: %u, atrasadas %u, "
            "copia %.2f ms | CPU do processo %.1f%% (%.1f ms por quadro do jogo) | rng %08x\n",
            port_pad_mode == 2 ? "repeticao" : "gravacao", g_frame, wall / 1e3, g_frame * 1e3 / (wall > 0 ? wall : 1),
            g_st.draws, g_st.drawSum / d, pct(0.50), pct(0.90), pct(0.99), g_st.drawMax, g_st.over33, g_st.wSum / d,
            g_st.wHist[0], g_st.wHist[1], g_st.wHist[2], g_st.wHist[3], g_st.wHist[4], g_st.wHist[5], g_st.wHist[6],
            g_st.wHist[7], g_st.shown, g_st.shown * 1e3 / (wall > 0 ? wall : 1), g_st.gaps[1], g_st.gaps[2],
            g_st.gaps[3], g_st.gaps[4], g_st.late, g_st.copySum / s, wall > 0 ? cpu * 100.0 / wall : 0,
            g_frame ? cpu / g_frame : 0, Port_RandPeek());
    fflush(stderr);
}

/* ---------------------------------------------------------------- gravacao / repeticao */
void port_replay_init(void) {
    const char* play = getenv("OOT_PAD_PLAY");
    const char* rec = getenv("OOT_PAD_RECORD");
    const char* e = getenv("OOT_PAD_MAX");
    if (e != NULL && atol(e) > 0) {
        g_max = atol(e);
    }
    e = getenv("OOT_PAD_SHOTS");
    while (e != NULL && *e && g_nShots < 16) {
        g_shots[g_nShots++] = atol(e);
        e = strchr(e, ',');
        e = e ? e + 1 : NULL;
    }
    if (play != NULL && *play) {
        FILE* f = fopen(play, "rb");
        char m[8];
        long n;
        if (f == NULL || fread(m, 1, 8, f) != 8 || memcmp(m, k_magic, 8) != 0) {
            fprintf(stderr, "[pad] nao consegui ler a gravacao %s\n", play);
        } else {
            fseek(f, 0, SEEK_END);
            n = (ftell(f) - 8) / REC_SIZE;
            fseek(f, 8, SEEK_SET);
            g_play = (unsigned char*)malloc((size_t)(n > 0 ? n : 1) * REC_SIZE);
            if (g_play != NULL && n > 0 && fread(g_play, REC_SIZE, (size_t)n, f) == (size_t)n) {
                g_playN = n;
                port_pad_mode = 2;
                fprintf(stderr, "[pad] repeticao: %ld quadros do jogo de %s\n", n, play);
            } else {
                fprintf(stderr, "[pad] gravacao %s vazia ou incompleta\n", play);
            }
        }
        if (f != NULL) {
            fclose(f);
        }
    } else if (rec != NULL && *rec) {
        g_rec = fopen(rec, "wb");
        if (g_rec != NULL && fwrite(k_magic, 1, 8, g_rec) == 8) {
            port_pad_mode = 1;
            fprintf(stderr, "[pad] gravando em %s (para sozinha em %ld quadros do jogo)\n", rec, g_max);
        } else {
            fprintf(stderr, "[pad] nao consegui criar %s\n", rec);
        }
    }
}

/* z_play.c, Play_Init: com gravacao ou repeticao, sempre a mesma semente */
unsigned int Port_PadSeed(unsigned int seed) {
    return port_pad_mode ? 0x4F4F5450u : seed;
}

/* z_std_dma.c: leituras "em segundo plano" terminam na hora durante a gravacao/repeticao */
static pthread_mutex_t g_dmaMx = PTHREAD_MUTEX_INITIALIZER;
int Port_PadDmaSync(int lock) {
    if (!port_pad_mode) {
        return 0;
    }
    if (lock) {
        pthread_mutex_lock(&g_dmaMx);
    } else {
        pthread_mutex_unlock(&g_dmaMx);
    }
    return 1;
}

static void finish(void) {
    if (g_done) {
        return;
    }
    g_done = 1;
    if (g_rec != NULL) {
        fclose(g_rec);
        g_rec = NULL;
    }
    fprintf(stderr, "[pad] fim: quadro %ld rng %08x\n", g_frame, Port_RandPeek());
    summary();
    port_ss_quit_request();
}

/* padmgr.c, PadMgr_RequestPadData (depois de copiar): input = Input[0] do jogo */
void Port_PadHook(void* input, int gameRequest) {
    unsigned char* in = (unsigned char*)input;
    int i;
    if (!port_pad_mode) {
        return;
    }
    if (!gameRequest) {
        /* (a ocarina le os botoes pela thread do som, fora do quadro do jogo: entrega os do ultimo quadro, sem os
         * apertos, que ja contaram la) */
        if (port_pad_mode == 2) {
            memcpy(in, g_last, REC_INPUT);
            memset(in + 12, 0, 2);
            memset(in + 18, 0, 2);
        }
        return;
    }
    if (g_done) {
        if (port_pad_mode == 2) {
            memset(in, 0, REC_INPUT); /* (fechando: ninguem aperta nada) */
        }
        return;
    }
    if (g_frame == 0) {
        g_st.on = 1;
        g_st.t0 = now_ms();
        g_st.c0 = proc_cpu_ms();
    }
    if (port_pad_mode == 2) {
        if (g_frame >= g_playN) {
            finish();
            memset(in, 0, REC_INPUT);
            return;
        }
        memcpy(g_last, g_play + (size_t)g_frame * REC_SIZE, REC_SIZE);
        memcpy(in, g_last, REC_INPUT);
        for (i = 0; i < g_nShots; i++) {
            if (g_shots[i] == g_frame) {
                gfx_request_capture();
            }
        }
    } else {
        memcpy(g_last, in, REC_INPUT);
        g_last[REC_INPUT] = (unsigned char)(port_pad_live_jump != 0);
        g_last[REC_INPUT + 1] = (unsigned char)(port_pad_live_select_a != 0);
        g_last[REC_INPUT + 2] = g_last[REC_INPUT + 3] = 0;
        fwrite(g_last, REC_SIZE, 1, g_rec);
        if ((g_frame % 20) == 19) {
            fflush(g_rec);
        }
    }
    port_input_jump = g_last[REC_INPUT];
    port_input_select_a = g_last[REC_INPUT + 1];
    if ((g_frame % 100) == 0) {
        fprintf(stderr, "[pad] quadro %ld rng %08x\n", g_frame, Port_RandPeek());
    }
    g_frame++;
    if (port_pad_mode == 1 && g_frame >= g_max) {
        finish();
    }
}
