#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/gpio.h>
#include "driver/timer.h"

// ── Filas ────────────────────────────────────────────────────────────────────
#define FILA_1  23
#define FILA_2  22
#define FILA_3  21
#define FILA_4  19
#define FILA_5  18
#define FILA_6  5    // fila dedicada a las vidas

// ── Columnas rojas ───────────────────────────────────────────────────────────
#define COL_R1  33
#define COL_R2  25
#define COL_R3  26
#define COL_R4  27
#define COL_R5  14

// ── Columnas verdes ──────────────────────────────────────────────────────────
#define COL_V1  17
#define COL_V2  16
#define COL_V3  15
#define COL_V4  13
#define COL_V5  12

// ── Botones (input-only con pull-up externo) ────────────────────────
#define BTN_ARRIBA      36
#define BTN_ABAJO       39
#define BTN_DERECHA     34
#define BTN_IZQUIERDA   35
#define BTN_HIT         32

// ── Dimensiones y estados ────────────────────────────────────────────────────
#define N           5
#define FILA_VIDAS  5

#define ESPERANDO  0
#define JUGANDO    1
#define GAME_OVER  2

// ── Debounce ─────────────────────────────────────────────────────────────────
#define DEBOUNCE_US  150000ULL

// ── Arrays de pines ──────────────────────────────────────────────────────────
const int filas[6]  = {FILA_1, FILA_2, FILA_3, FILA_4, FILA_5, FILA_6};
const int cols_r[N] = {COL_R1, COL_R2, COL_R3, COL_R4, COL_R5};
const int cols_v[N] = {COL_V1, COL_V2, COL_V3, COL_V4, COL_V5};

// ── Variables del juego ──────────────────────────────────────────────────────
int estado         = ESPERANDO;
int jugador_fila   = 2;
int jugador_col    = 2;
int topo_fila      = 0;
int topo_col       = 0;
int vidas          = 5;
int marcador       = 0;
int tiempo_topo_us = 3000000;

static uint64_t topo_inicio_us = 0;

// ── Generador pseudoaleatorio ─────────────────────────────────────────────────
static uint32_t rand_seed = 1;

static uint32_t pseudo_random() {
    uint64_t now = 0;
    timer_get_counter_value(TIMER_GROUP_1, TIMER_0, &now);
    rand_seed ^= (uint32_t)(now & 0xFFFFFFFF);   // mezcla el tiempo actual
    rand_seed  = rand_seed * 1664525UL + 1013904223UL;
    return rand_seed;
}

// ── Multiplexado ─────────────────────────────────────────────────────────────
static int  mux_fila   = 0;
static bool fase_color = false;  // false = rojo, true = verde

static volatile bool flagM = false;

static bool IRAM_ATTR timer_isr_M(void* arg) {
    flagM = true;
    return true;
}

// ── Estado anterior de botones ───────────────────────────────────────────────
static int prev_arr = 1, prev_aba = 1, prev_der = 1, prev_izq = 1, prev_hit = 1;
static uint64_t last_arr = 0, last_aba = 0, last_der = 0, last_izq = 0, last_hit = 0;

// ── Detección de flanco con debounce ─────────────────────────────────────────
static inline bool btn_flanco(int pin, int *prev, uint64_t *last_time, uint64_t now) {
    int nivel = gpio_get_level(pin);
    if (nivel == 0 && *prev == 1 && (now - *last_time) > DEBOUNCE_US) {
        *prev      = 0;
        *last_time = now;
        return true;
    }
    if (nivel == 1) *prev = 1;
    return false;
}

void apagar_matriz() {
    for (int i = 0; i < 6; i++) gpio_set_level(filas[i], 0);
    for (int i = 0; i < N; i++) {
        gpio_set_level(cols_r[i], 0);
        gpio_set_level(cols_v[i], 0);
    }
}

void nuevo_topo(uint64_t now) {
    topo_fila = pseudo_random() % N;
    topo_col  = pseudo_random() % N;
    while (topo_fila == jugador_fila && topo_col == jugador_col) {
        topo_fila = pseudo_random() % N;
        topo_col  = pseudo_random() % N;
    }
    topo_inicio_us = now;
}

// ── Multiplexado ─────────────────────────────────────────────────────────────
void mux_step() {
    apagar_matriz();

    int f = mux_fila;

    if (!fase_color) {
        // ── Fase roja ─────────────────────────────────────────────────────────
        if (estado == JUGANDO) {
            if (f == topo_fila)
                gpio_set_level(cols_r[topo_col], 1);

            if (f == FILA_VIDAS) {
                for (int i = 0; i < vidas && i < N; i++)
                    gpio_set_level(cols_r[i], 1);
            }
        }
        if (estado == ESPERANDO) {
            if (f == 0 || f == 4) {
                gpio_set_level(cols_r[0], 1);
                gpio_set_level(cols_r[4], 1);
            }
        }

    } else {
        // ── Fase verde ────────────────────────────────────────────────────────
        if (estado == JUGANDO) {
            if (f == jugador_fila)
                gpio_set_level(cols_v[jugador_col], 1);
        }
        if (estado == GAME_OVER) {
            for (int c = 0; c < N; c++) {
                if ((f * N + c) < marcador)
                    gpio_set_level(cols_v[c], 1);
            }
        }
        if (estado == ESPERANDO) {
            if (f == 0 || f == 4) {
                gpio_set_level(cols_v[0], 1);
                gpio_set_level(cols_v[4], 1);
            }
        }
    }

    gpio_set_level(filas[f], 1);

    // Avanzar fase: primero rojo luego verde, luego siguiente fila
    fase_color = !fase_color;
    if (!fase_color) {
        mux_fila = (mux_fila + 1) % 6;
    }
}

// ── app_main ─────────────────────────────────────────────────────────────────
void app_main() {

    // Timer 0,0 — multiplexado 1ms
    timer_config_t config_mux = {
        .divider     = 80,
        .counter_dir = TIMER_COUNT_UP,
        .counter_en  = TIMER_PAUSE,
        .alarm_en    = TIMER_ALARM_EN,
        .auto_reload = true
    };

    // Timer 1,0 — free-running para debounce y tiempo del topo
    timer_config_t config_free = {
        .divider     = 80,
        .counter_dir = TIMER_COUNT_UP,
        .counter_en  = TIMER_PAUSE,
        .alarm_en    = TIMER_ALARM_DIS,
        .auto_reload = false
    };

    timer_init(TIMER_GROUP_0, TIMER_0, &config_mux);
    timer_init(TIMER_GROUP_1, TIMER_0, &config_free);

    timer_set_counter_value(TIMER_GROUP_0, TIMER_0, 0);
    timer_set_counter_value(TIMER_GROUP_1, TIMER_0, 0);

    timer_set_alarm_value(TIMER_GROUP_0, TIMER_0, 1000);  // 1ms

    timer_isr_callback_add(TIMER_GROUP_0, TIMER_0, timer_isr_M, NULL, 0);
    timer_enable_intr(TIMER_GROUP_0, TIMER_0);

    timer_start(TIMER_GROUP_0, TIMER_0);
    timer_start(TIMER_GROUP_1, TIMER_0);

    // Salidas
    gpio_config_t out_conf = {
        .pin_bit_mask = 0,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE
    };
    for (int i = 0; i < 6; i++) out_conf.pin_bit_mask |= (1ULL << filas[i]);
    for (int i = 0; i < N; i++) {
        out_conf.pin_bit_mask |= (1ULL << cols_r[i]);
        out_conf.pin_bit_mask |= (1ULL << cols_v[i]);
    }
    gpio_config(&out_conf);

    // Entradas — sin pull-up interno (pull-up externo en hardware)
    gpio_config_t in_conf = {
        .pin_bit_mask = (1ULL << BTN_ARRIBA)|(1ULL << BTN_ABAJO)|
                        (1ULL << BTN_DERECHA)|(1ULL << BTN_IZQUIERDA)|
                        (1ULL << BTN_HIT),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE
    };
    gpio_config(&in_conf);

    apagar_matriz();

    // Pseudorandom con el timer libre para más variedad
    uint64_t seed_init = 0;
    timer_get_counter_value(TIMER_GROUP_1, TIMER_0, &seed_init);
    rand_seed = (uint32_t)(seed_init ^ 0xDEADBEEF);

    // ── Loop principal ────────────────────────────────────────────────────────
    while (1) {

        uint64_t now = 0;
        timer_get_counter_value(TIMER_GROUP_1, TIMER_0, &now);

        if (flagM) {
            flagM = false;
            mux_step();
        }

        // ── ESPERANDO ────────────────────────────────────────────────────────
        if (estado == ESPERANDO) {
            if (btn_flanco(BTN_HIT, &prev_hit, &last_hit, now)) {
                vidas          = 5;
                marcador       = 0;
                tiempo_topo_us = 3000000;
                jugador_fila   = 2;
                jugador_col    = 2;
                nuevo_topo(now);
                estado = JUGANDO;
            }
        }

        // ── JUGANDO ──────────────────────────────────────────────────────────
        if (estado == JUGANDO) {

            if (btn_flanco(BTN_ARRIBA,    &prev_arr, &last_arr, now)) { if (jugador_fila > 0) jugador_fila--; }
            if (btn_flanco(BTN_ABAJO,     &prev_aba, &last_aba, now)) { if (jugador_fila < 4) jugador_fila++; }
            if (btn_flanco(BTN_DERECHA,   &prev_der, &last_der, now)) { if (jugador_col  < 4) jugador_col++;  }
            if (btn_flanco(BTN_IZQUIERDA, &prev_izq, &last_izq, now)) { if (jugador_col  > 0) jugador_col--;  }

            bool topo_expiro = ((now - topo_inicio_us) >= (uint64_t)tiempo_topo_us);

            if (btn_flanco(BTN_HIT, &prev_hit, &last_hit, now)) {
                if (jugador_fila == topo_fila && jugador_col == topo_col) {
                    // Golpe exitoso
                    marcador++;
                    if (tiempo_topo_us > 500000) tiempo_topo_us -= 75000;
                    if (tiempo_topo_us < 500000) tiempo_topo_us = 500000;
                    nuevo_topo(now);
                    topo_expiro = false;
                } else {
                    // Fallo
                    vidas--;
                    topo_expiro = false;
                    if (vidas <= 0) estado = GAME_OVER;
                }
            }

            if (estado == JUGANDO && topo_expiro) {
                vidas--;
                if (vidas <= 0) {
                    estado = GAME_OVER;
                } else {
                    nuevo_topo(now);
                }
            }
        }

        // ── GAME_OVER ────────────────────────────────────────────────────────
        if (estado == GAME_OVER) {
            if (btn_flanco(BTN_HIT, &prev_hit, &last_hit, now)) {
                estado       = ESPERANDO;
                jugador_fila = 2;
                jugador_col  = 2;
            }
        }
    }
}