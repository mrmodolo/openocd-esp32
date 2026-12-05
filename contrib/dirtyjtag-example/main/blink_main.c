#include "soc/gpio_reg.h"
#include "soc/io_mux_reg.h"
#include "soc/gpio_sig_map.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define LED 2

void app_main(void) {
    PIN_FUNC_SELECT(IO_MUX_GPIO2_REG, PIN_FUNC_GPIO);                  // IO_MUX: pino como GPIO
    REG_WRITE(GPIO_FUNC0_OUT_SEL_CFG_REG + LED * 4, SIG_GPIO_OUT_IDX); // GPIO Matrix: saída simples
    REG_WRITE(GPIO_ENABLE_W1TS_REG, 1 << LED);                         // habilita saída (≈ MODER)

    for (;;) {
        REG_WRITE(GPIO_OUT_W1TS_REG, 1 << LED);  // set   (≈ BSRR baixo)
        vTaskDelay(pdMS_TO_TICKS(500));
        REG_WRITE(GPIO_OUT_W1TC_REG, 1 << LED);  // clear (≈ BSRR alto)
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
