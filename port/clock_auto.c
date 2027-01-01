/*
 * clock_auto.c -- clock automatico da CPU (opcao auto_clock; lote 309).
 *
 * A ideia e do Regis: a imagem na resolucao maxima pelo maior tempo possivel, e menos MHz quando sobra tempo. O teto e a
 * opcao cpu_clock (1800 no Mini Plus, 1600 nos outros) e o piso auto_clock_min (1200, o do sistema), de 100 em 100:
 *  - um desenho apertado sobe o clock na hora, antes de a resolucao dinamica tirar pontos (gx_hr_pass_end);
 *  - com a imagem abaixo da maxima o clock e sempre o teto;
 *  - desce quando, com a imagem na maxima, os desenhos dos ultimos segundos ainda caberiam com folga num clock menor.
 *    Se apertar logo depois de descer, a espera para descer de novo dobra (2 a 8 s).
 *
 * O PLL e trocado daqui (os registradores do cpuclock do OnionOS, na mesma sequencia, sem abrir outro programa no meio do
 * jogo): 0,12 a 0,25 ms, medido no emulador de PS1 (lote 102 de la). So entre clocks com o mesmo divisor (800 a 2000).
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

extern int port_opt_clock;
int port_opt_clock_auto = 1;
int port_opt_clock_min = 1200;

static volatile uint16_t* g_pll;
static int g_cur;          /* MHz agora (0 = o automatico ainda nao comecou) */
static int g_off;          /* desistiu (o PLL nao aceitou) */
static volatile int g_redo; /* o sistema mexeu no clock: por de novo */
static int g_n, g_settle, g_fail;
static double g_m1, g_m2;  /* os 2 desenhos mais demorados da janela */
static uint64_t g_tChange, g_tDown, g_wait = 2000000000ull;
static unsigned g_ups, g_downs, g_hist[20];
static uint32_t g_swMax;

static uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

static int pll_set(int mhz) {
#ifdef TARGET_MIYOO
    uint32_t lpf;
    uint64_t t0;
    if (g_pll == NULL) {
        int fd = open("/dev/mem", O_RDWR | O_SYNC);
        void* m = fd >= 0 ? mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x1F206000) : MAP_FAILED;
        if (fd >= 0) {
            close(fd);
        }
        if (m == MAP_FAILED) {
            return -1;
        }
        g_pll = (volatile uint16_t*)m;
    }
    if ((g_pll[0x232] & 0xF) != 1 || mhz < 800 || mhz > 1800) { /* (divisor 2) */
        return -1;
    }
    lpf = (uint32_t)(432000000ull * 524288ull / ((uint32_t)mhz * 1000000u / 16u));
    t0 = now_ns();
    g_pll[0x2A8] = 0;
    g_pll[0x2AE] = 0x000F;
    g_pll[0x2A4] = (uint16_t)lpf;
    g_pll[0x2A6] = (uint16_t)(lpf >> 16);
    g_pll[0x2B0] = 1;
    g_pll[0x2B2] |= 0x1000;
    g_pll[0x2A8] = 1;
    while (!(g_pll[0x2BA] & 1)) {
        if (now_ns() - t0 > 20000000ull) {
            return -1;
        }
    }
    g_pll[0x2A0] = (uint16_t)lpf;
    g_pll[0x2A2] = (uint16_t)(lpf >> 16);
    t0 = (now_ns() - t0) / 1000;
    if (t0 > g_swMax) {
        g_swMax = (uint32_t)t0;
    }
    return 0;
#else
    (void)mhz;
    return -1;
#endif
}

static void window(void) {
    g_n = 0;
    g_m1 = g_m2 = 0.0;
}

/* troca o clock; devolve quanto muda o tempo de um desenho (antigo / novo), 1 se nao trocou */
static double go(int mhz) {
    const int old = g_cur;
    window();
    if (pll_set(mhz) != 0) {
        if (++g_fail >= 3) {
            g_off = 1;
            fprintf(stderr, "[relogio] automatico desligado: o PLL nao aceitou %d MHz\n", mhz);
        }
        return 1.0;
    }
    g_cur = mhz;
    g_settle = 3;
    g_tChange = now_ns();
    return (double)old / (double)mhz;
}

/* clock de agora, MHz */
int port_clk_mhz(void) {
    return g_cur != 0 ? g_cur : port_opt_clock;
}

/* fim de um desenho (thread do desenho): ms deste, media prevista (ema), 2 seguidos bem acima do alvo (spike), topo = a
 * imagem esta na resolucao maxima, alvo em ms. Devolve o fator pelo qual o tempo dos desenhos muda (1 = nada) */
double port_clk_draw(double ms, double ema, int spike, int topo, double alvo) {
    const int hi = port_opt_clock > 1800 ? 1800 : port_opt_clock;
    const int lo = port_opt_clock_min < 1000 ? 1000 : port_opt_clock_min;
    uint64_t t;
    if (!port_opt_clock_auto || g_off || hi <= lo) {
        return 1.0;
    }
    if (g_cur == 0) {
        g_cur = hi; /* (port_main.c ja pos o clock da opcao) */
        g_tChange = now_ns();
    }
    if (g_redo) {
        g_redo = 0;
        pll_set(g_cur);
    }
    g_hist[g_cur / 100 < 20 ? g_cur / 100 : 19]++;
    if (g_settle > 0) {
        g_settle--;
    }
    g_n++;
    if (ms > g_m1) {
        g_m2 = g_m1;
        g_m1 = ms;
    } else if (ms > g_m2) {
        g_m2 = ms;
    }
    if (g_cur < hi) {
        if (!topo || (g_settle == 0 && (ema > alvo * 0.95 || spike)) || ms > alvo * 1.08) {
            int f = hi;
            t = now_ns();
            if (topo) {
                const double m = spike && ms > ema ? ms : ema;
                f = ((int)(g_cur * m / (alvo * 0.86)) + 99) / 100 * 100;
                if (f < g_cur + 100) {
                    f = g_cur + 100;
                }
                if (f > hi) {
                    f = hi;
                }
            }
            g_wait = t - g_tDown < 6000000000ull ? (g_wait < 8000000000ull ? g_wait * 2 : 8000000000ull) : 2000000000ull;
            g_ups++;
            return go(f);
        }
    }
    if (topo && g_cur > lo && g_n >= 45) {
        t = now_ns();
        /* (o maior de todos pode ser um tropeco isolado: vale o segundo) */
        if (t - g_tChange >= g_wait && g_m2 * g_cur / (g_cur - 100) < alvo * 0.88) {
            /* (lote 311) direto para o menor clock em que ainda cabe: de 100 em 100, a espera entre as descidas deixava
             * as cenas leves quase todas no teto */
            int f = ((int)(g_m2 * g_cur / (alvo * 0.88)) + 100) / 100 * 100;
            if (f < lo) {
                f = lo;
            }
            if (f > g_cur - 100) {
                f = g_cur - 100;
            }
            g_tDown = t;
            g_downs++;
            return go(f);
        }
        if (g_n >= 90) {
            window();
        }
    }
    return 1.0;
}

/* MHz que a CPU deve ter agora (guarda do clock, port_main.c); 0 = o automatico nao manda */
int port_clk_want(void) {
    return port_opt_clock_auto && !g_off ? g_cur : 0;
}
void port_clk_redo(void) {
    g_redo = 1;
}

void port_clk_print(void) {
    unsigned tot = 0, i;
    double sum = 0.0;
    for (i = 0; i < 20; i++) {
        tot += g_hist[i];
        sum += (double)g_hist[i] * i * 100.0;
    }
    if (tot == 0) {
        return;
    }
    fprintf(stderr, "[relogio] media %.0f MHz |", sum / tot);
    for (i = 0; i < 20; i++) {
        if (g_hist[i]) {
            fprintf(stderr, " %u: %u%%", i * 100, (g_hist[i] * 100u + tot / 2) / tot);
        }
    }
    fprintf(stderr, " | subiu %u, desceu %u, troca mais lenta %u us\n", g_ups, g_downs, g_swMax);
}
