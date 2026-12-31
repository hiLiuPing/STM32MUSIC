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

/* 电池安全关机电压 / 满电电压 / 取消阈值（单节锂电 + TPS7A2033 3.3V LDO）：
 * TPS7A2033 压降典型约 150~170mV、最大约 250mV（300mA），3.3V + 250mV = 3.55V，
 * 再留少量电池内阻/线损余量，因此以 3.55V 作为安全关机电压（0% 可用容量），
 * 4.20V 作为满电（100%）。SoC 由 VCELL 按 3.55~4.20V 分段线性映射得到。 */
#define BATTERY_SAFE_OFF_VOLTAGE   3.55f
#define BATTERY_SAFE_OFF_CANCEL    3.62f
#define BATTERY_FULL_VOLTAGE       4.20f

/* 电池 / 环境数据快照：跨任务读取统一走该接口（内部临界区拷贝，避免读到半更新值） */
typedef struct
{
    float soc;
    float voltage;
    float temp;
    float hum;
} sensor_snapshot_t;

void Sensors_GetSnapshot(sensor_snapshot_t *out);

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
