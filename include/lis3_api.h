#ifndef LIS3_API_H
#define LIS3_API_H

#ifdef __cplusplus
extern "c" {
#endif



static void write_reg(uint8_t reg, uint8_t val);
static int read_reg_single(uint8_t reg, uint8_t *out);
static int read_data_multi(uint8_t start, uint8_t *out, size_t len);
void lis3_api_starter(void);


#ifdef __cplusplus
}
#endif

#endif //LIS3_API_H