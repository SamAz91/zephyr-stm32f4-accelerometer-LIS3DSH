
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/arch/cpu.h>
#include <stdint.h>
#include <string.h>

#include "lis3_api.h"


// LIS3DSHTR registers
#define LIS3DSH_CTRL_REG4     0x20
#define LIS3DSH_CTRL_REG5     0x24
#define LIS3DSH_CTRL_REG6     0x25
#define LIS3DSH_OUT_X_L       0x28
#define LIS3DSHTR_WHO_AM_I    0x0F
#define LIS3DSHTR_READ_FLAG   0x80
#define LIS3DSHTR_WRITE_FLAG  0x7F

#define ARCH_STACK_PTR_ALIGN   8

#define STACKSIZE             1024
#define PRIORITY5               5
#define PRIORITY6               6

#define CS_PIN                 3
#define LIS3DSHTR_READ_FLAG   0x80
#define LIS3DSHTR_WRITE_FLAG  0x7F


static struct  k_thread thread_initialize_accel;
static struct  k_thread thread_reader_accel;

K_THREAD_STACK_DEFINE(accel_init_stack,STACKSIZE);
K_THREAD_STACK_DEFINE(accel_reader_stack,STACKSIZE);


K_SEM_DEFINE(sem_accel_ready, 0, 1); // initially locked

// SPI device and CS GPIO
const struct device *cs_dev = DEVICE_DT_GET(DT_NODELABEL(gpioe));
const struct device *spi_dev = DEVICE_DT_GET_OR_NULL(DT_NODELABEL(spi1));

struct spi_config spi_cfg = 
{
    .frequency = 500000,
    .operation = SPI_WORD_SET(8) | SPI_TRANSFER_MSB | SPI_OP_MODE_MASTER,
    .slave = 0,
    .cs = NULL
};



static void write_reg(uint8_t reg, uint8_t val)
{
    uint8_t tx_buf[2]={reg & LIS3DSHTR_WRITE_FLAG , val};
    const struct spi_buf tx ={.buf = tx_buf , .len = 2};
    const struct spi_buf_set tx_set = {.buffers = &tx , .count = 1};

    gpio_pin_set(cs_dev,CS_PIN,0);// CS low
    int ret = spi_write(spi_dev,&spi_cfg,&tx_set);
    gpio_pin_set(cs_dev,CS_PIN,1);// CS high
    if (ret != 0) {
        printk("SPI write failed for reg 0x%02X: %d\n", reg, ret);
    } else {
        printk("Wrote 0x%02X to reg 0x%02X\n", val, reg);
    }

};


static int read_reg_single(uint8_t reg, uint8_t *out)
{
    uint8_t tx_buf[2] = {reg | LIS3DSHTR_READ_FLAG , 0x00};
    uint8_t rx_buf[2] = {0x00, 0x00};

    const struct spi_buf tx = {.buf = tx_buf , .len = 2};
    const struct spi_buf_set tx_set= {.buffers = &tx , .count =1};
    const struct spi_buf rx = {.buf = rx_buf , .len = 2};
    const struct spi_buf_set rx_set= {.buffers = &rx , .count =1}; 

    gpio_pin_set(cs_dev,CS_PIN,0);// CS low
    int ret = spi_transceive(spi_dev,&spi_cfg,&tx_set,&rx_set);
    gpio_pin_set(cs_dev,CS_PIN,1);// CS high

    if (ret != 0) {
        printk("SPI single read failed for reg 0x%02X: %d\n", reg, ret);
        return ret;
    }

    *out = rx_buf[1];
    printk("Read 0x%02X from reg 0x%02X\n", *out, reg);
    return 0;
};


static int read_data_multi(uint8_t start, uint8_t *out, size_t len)
{
        uint8_t tx_buf[1] = { start | LIS3DSHTR_READ_FLAG }; // Rely on CTRL_REG6 auto-increment
    uint8_t rx_buf[len + 1];
    memset(rx_buf, 0, len + 1);

    const struct spi_buf tx = { .buf = tx_buf, .len = 1 };
    const struct spi_buf_set tx_set = { .buffers = &tx, .count = 1 };
    const struct spi_buf rx = { .buf = rx_buf, .len = len + 1 };
    const struct spi_buf_set rx_set = { .buffers = &rx, .count = 1 };

    gpio_pin_set(cs_dev, 3, 0); // CS low
    int ret = spi_transceive(spi_dev, &spi_cfg, &tx_set, &rx_set);
    gpio_pin_set(cs_dev, 3, 1); // CS high

    if (ret != 0) {
        printk("SPI multi read failed for reg 0x%02X: %d\n", start, ret);
        return ret;
    }

    memcpy(out, rx_buf + 1, len);
    return 0;
};


void threadinitial(void *a , void *b , void *c)
{
    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);

     // SPI and CS checks
    if (!device_is_ready(spi_dev)) {
        printk("SPI1 device not ready! Check device tree.\n");
        return; // thread exits
    }

    if (!device_is_ready(cs_dev)) {
        printk("CS GPIO device not ready! Check device tree.\n");
        return; // thread exits
    }

    int ret = gpio_pin_configure(cs_dev, 3, GPIO_OUTPUT_INACTIVE);
    if (ret != 0) {
        printk("Failed to configure CS pin (PE3): %d\n", ret);
        return; // thread exits
    }

    // LIS3DSHTR init
    write_reg(LIS3DSH_CTRL_REG4, 0x67);
    k_msleep(20);
    write_reg(LIS3DSH_CTRL_REG6, 0x10);
    k_msleep(20);

    // WHO_AM_I check
    uint8_t who_am_i = 0;
    for (int attempts = 0; attempts < 3; attempts++) {
        if (read_reg_single(LIS3DSHTR_WHO_AM_I, &who_am_i) == 0) {
            printk("WHO_AM_I = 0x%02X\n\n", who_am_i);
            break;
        }
        k_msleep(10);
    }

    if (who_am_i != 0x3F) {
        printk("WHO_AM_I incorrect. Check wiring.\n");
        return; // thread exits
    }

    // Signal reader thread
    k_sem_give(&sem_accel_ready);
    printk("Initialization done, reader thread can start.\n\n");
    
    // Thread exits automatically after returning
}


void thread_reader(void *a, void *b, void *c)
{

    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);
    
    // Wait until the semaphore is released
    k_sem_take(&sem_accel_ready, K_FOREVER); 

    // Now the thread can start its main work
    while (1) {
          uint8_t accel_data[6] = {0};
        if (read_data_multi(LIS3DSH_OUT_X_L, accel_data, 6) == 0) {
            // Convert to 16-bit values (2's complement)
            int16_t x = (int16_t)(accel_data[0] | (accel_data[1] << 8));
            int16_t y = (int16_t)(accel_data[2] | (accel_data[3] << 8));
            int16_t z = (int16_t)(accel_data[4] | (accel_data[5] << 8));

            // Debug: print raw 16-bit values
            //printk("Raw accel: X=%d, Y=%d, Z=%d\n", x, y, z);

            // Accel[g] = Raw × Sensitivity
            // For ±2g: Sensitivity = ~0.06 mg/LSB
            double x_g = x * 0.00006; 
            double y_g = y * 0.00006;
            double z_g = z * 0.00006;

             // Validate range (±2g = ±32768 * 0.00006 = ±1.96608 g)
            if (x_g < -1.96608 || x_g > 1.96608 ||
                y_g < -1.96608 || y_g > 1.96608 ||
                z_g < -1.96608 || z_g > 1.96608) {
                printk("Warning: Accel values out of range!\n\n");
            }

           // Format as string with sign (e.g., "X=0.1322,Y=-0.1509,Z=1.0457")
            char accel_str[64];
            int32_t x_g10000 = (int32_t)(x_g * 10000);
            int32_t y_g10000 = (int32_t)(y_g * 10000);
            int32_t z_g10000 = (int32_t)(z_g * 10000);
            snprintf(accel_str, sizeof(accel_str),
            "X=%s%d.%04d,Y=%s%d.%04d,Z=%s%d.%04d",
             x_g10000 < 0 ? "-" : "", abs(x_g10000 / 10000), abs(x_g10000 % 10000),
             y_g10000 < 0 ? "-" : "", abs(y_g10000 / 10000), abs(y_g10000 % 10000),
             z_g10000 < 0 ? "-" : "", abs(z_g10000 / 10000), abs(z_g10000 % 10000));
            printk("Accel (g): %s\n\n", accel_str);
        }

        k_msleep(1000);
    }
}


// Trigger function to start threads
void lis3_api_starter(void) {
        // Create threads
k_tid_t init_thread = k_thread_create(&thread_initialize_accel, accel_init_stack, STACKSIZE,
                                      threadinitial, NULL, NULL, NULL,
                                      PRIORITY5, 0, K_NO_WAIT);

k_tid_t read_thread = k_thread_create(&thread_reader_accel, accel_reader_stack, STACKSIZE,
                                      thread_reader, NULL, NULL, NULL,
                                      PRIORITY6, 0, K_NO_WAIT);
}

