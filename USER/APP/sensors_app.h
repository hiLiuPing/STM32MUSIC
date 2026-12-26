/* app_sensors.h */

#ifndef __SENSORS_APP_H
#define __SENSORS_APP_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include "sht40_reg.h"
#include "max17048_reg.h"
#include "i2c_bus.h"
#include "lis3dh_reg.h"

typedef struct
{
    I2C_Bus_t *bus;
    uint16_t dev_addr;
} generic_i2c_t;

typedef struct
{
    int16_t x[2];
    int16_t y[2];
    int16_t z[2];
    uint8_t buf_idx;
    lis3dh_ctx_t ctx;
} motion_module_t;

/* MAX17048 */
typedef struct
{
    float soc;

    float voltage;

    max17048_ctx_t ctx;

} battery_module_t;

/* SHT40 */
typedef struct
{
    float temp;

    float hum;

    sht40_ctx_t ctx;

} env_module_t;

extern motion_module_t g_sensors_motion;
extern battery_module_t g_sensors_battery;
extern env_module_t g_sensors_environment;

/* STM32F407 当前只配置了 I2C1（PB6/PB7），三颗传感器共用该总线。
 * 若后续在 CubeMX 增加 I2C2，只需在 sensors_app.c 把 dev_xxx.bus 改为对应总线。 */
extern I2C_Bus_t i2c_bus_1;

int32_t APP_Sensors_Init(void);
int32_t APP_Sensors_Update(void);
void Motion_SwapBuffer(motion_module_t *m);
void Update_Motion(motion_module_t *m);

void Update_Env(env_module_t *m);
void Update_Battery(battery_module_t *m);

#ifdef __cplusplus
}
#endif

#endif
