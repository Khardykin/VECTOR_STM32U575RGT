/**
  ******************************************************************************
  * @file    bme280_com.c
  * @brief   BME280 (I2C1, 0x76): температура/влажность/давление (CONFIG_BME)
  *
  *          Обёртка над вендорным Src/BME280/bme280.c (Bosch). API:
  *          bme280_init_com(), bme280_measure() - 0 = данные обновлены
  *          (Temperature/Humidity/Pressure в sensors_status), 1 = не готово,
  *          <0 = ошибка. Калибровка (VECTOR_BME_CALIBRATION): Calib_bme280_Temp()
  *          и Calib_bme280_Pressure() по флагу flag_temp/flag_pressure считают
  *          поправки и кладут их в Sns_Cfg_struct.Config_tempcal (сохраняются
  *          в конфиге); измерение прибавляет поправки. Владелец шины - Measure
  *          Task: init из sensors_init(), измерение раз в секунду из
  *          sensors_read() (main_vector.c); серия ошибок ->
  *          Vector_Search_Temp_Start() (weak-заглушка). Живость чипа -
  *          бит SENSORS_OK_BME.
  ******************************************************************************
  */
/* Инклуды проекта - В ОДНОМ МЕСТЕ (агрегатор main_vector.h): bme280_com.h
   (при CONFIG_BME), string (memcpy). Vendor-заголовок драйвера Bosch остаётся
   локальным - он нужен только этому модулю.                                 */
#include "main_vector.h"
#include "BME280/bme280.h"

#if (CONFIG_BME)


static BME280_INTF_RET_TYPE bme280_i2c_read(uint8_t reg_addr, uint8_t *data, uint32_t len, void *intf_ptr);
static BME280_INTF_RET_TYPE bme280_i2c_write(uint8_t reg_addr, const uint8_t *data, uint32_t len, void *intf_ptr);
static void bme280_delay_us(uint32_t period, void *intf_ptr);
static void bme280_interface_selection(struct bme280_dev *dev);
/*! Variable that holds the I2C device address or SPI chip selection */
static uint8_t dev_addr;
struct bme280_dev dev;
struct bme280_data comp_data;
struct bme280_settings settings;
int8_t rslt = 0;
static uint8_t count_err = 0;
uint32_t period = 0;

BME280_INTF_RET_TYPE bme280_i2c_read(uint8_t reg_addr, uint8_t *data, uint32_t len, void *intf_ptr)
{
	dev_addr = *(uint8_t*)intf_ptr;

	if(I2C_Master_Transmit(PERIPH_I2C_BME280, (dev_addr << 1), &reg_addr, 1, BME280_TIME_ERR_I2C) != I2C_OK)
		return BME280_E_NULL_PTR;
	if(I2C_Master_Receive(PERIPH_I2C_BME280, (dev_addr << 1), data, len, BME280_TIME_ERR_I2C) != I2C_OK)
		return BME280_E_NULL_PTR;

	return BME280_OK;
}

void bme280_delay_us(uint32_t period, void *intf_ptr)
{
	Delay(period/1000);
}

BME280_INTF_RET_TYPE bme280_i2c_write(uint8_t reg_addr, const uint8_t *data, uint32_t len, void *intf_ptr)
{
	/* Статический буфер вместо malloc(): в оригинале память не освобождалась
	   (утечка на каждой записи), а команда BME280 короче 8 байт.            */
	uint8_t buf[8];

	if((len + 1u) > sizeof(buf))
		return BME280_E_INVALID_LEN;

	buf[0] = reg_addr;
	memcpy(buf +1, data, len);
	dev_addr = *(uint8_t*)intf_ptr;

	if(I2C_Master_Transmit(PERIPH_I2C_BME280, (dev_addr << 1), (uint8_t*)buf, len + 1, BME280_TIME_ERR_I2C) != I2C_OK)
		return BME280_E_NULL_PTR;

	return BME280_OK;
}

int8_t bme280_init_com(void)
{
	rslt = 0;
	count_err ++;
	if(count_err >= 5){
		count_err = 5;
		Vector_Search_Temp_Start(2);
	}

	bme280_interface_selection(&dev);

	rslt |= bme280_init(&dev);
//	if(rslt == BME280_E_DEV_NOT_FOUND){
//		SET_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_STS4);
//	}

	rslt |= bme280_get_sensor_settings(&settings, &dev);
	/* Configuring the over-sampling rate, filter coefficient and standby time */
	/* Overwrite the desired settings */
	settings.filter = BME280_FILTER_COEFF_2;

	/* Over-sampling rate for humidity, temperature and pressure */
	settings.osr_h = BME280_OVERSAMPLING_1X;
	settings.osr_p = BME280_OVERSAMPLING_1X;
	settings.osr_t = BME280_OVERSAMPLING_8X;

	/* Setting the standby time */
	settings.standby_time = BME280_STANDBY_TIME_0_5_MS;

	rslt |= bme280_set_sensor_settings(BME280_SEL_ALL_SETTINGS, &settings, &dev);

	/* Always set the power mode after setting the configuration */
	rslt |= bme280_set_sensor_mode(BME280_POWERMODE_NORMAL, &dev);
//	rslt = bme280_set_sensor_mode(BME280_POWERMODE_FORCED, &dev);

	/* Calculate measurement time in microseconds */
	rslt |= bme280_cal_meas_delay(&period, &settings);

	return rslt;
}

static void bme280_interface_selection(struct bme280_dev *dev)
{
	/* BME280*/
	dev_addr = BME280_I2C_ADDR_PRIM;
	dev->read = bme280_i2c_read;
	dev->write = bme280_i2c_write;
	dev->intf = BME280_I2C_INTF;
	/* Holds the I2C device addr or SPI chip selection */
	dev->intf_ptr = &dev_addr;
	/* Configure delay in microseconds */
	dev->delay_us = bme280_delay_us;

	if(I2C_IsBusy(PERIPH_I2C_BME280))
	{
		I2C_ReConfig(PERIPH_I2C_BME280);
	}

	Delay(100);
}


int8_t bme280_measure(void) /* pSnsCfg не используется - данные в sensors_status */	/* 0 = данные обновлены, 1 = не готово, <0 = ошибка */
{
	uint8_t status_reg = 0;

	rslt = bme280_get_regs(BME280_REG_STATUS, &status_reg, 1, &dev);
	if(rslt != BME280_OK){
		count_err ++;
		return -1;
	}
	if((status_reg & BME280_STATUS_MEAS_DONE)){
		count_err = 0;
		/* Measurement time delay given to read sample */
		dev.delay_us(period, dev.intf_ptr);

		/* Read compensated data */
		rslt = bme280_get_sensor_data(BME280_ALL, &comp_data, &dev);

#if VECTOR_BME_CALIBRATION
		/* Калибровка по запросу COM: эталон задан регистром, поправка
		   считается здесь и хранится в Config_tempcal (см. Calib_bme280_*). */
		Calib_bme280_Temp(comp_data.temperature);
		Calib_bme280_Pressure(comp_data.pressure / 1000.0f);
#endif
		/* Поправки применяются всегда (0 = калибровка не выполнялась). */
		sensors_status.Temperature = comp_data.temperature
		                           + Sns_Cfg_struct.Config_tempcal.temperature_calib_offset;  /* T C */
		sensors_status.Humidity = comp_data.humidity;                                   /* %   */
		sensors_status.Pressure = (comp_data.pressure / 1000.0f)
		                        + Sns_Cfg_struct.Config_tempcal.pressure_calib_offset;  /* hPa */
		return 0;
	}
	else{
		count_err ++;
		if(count_err >= 10){
			count_err = 0;
			Vector_Search_Temp_Start(0);
			Sys_Cfg_Lock();		/* StateErr RMW из нескольких потоков - под
							   блокировкой конфига (п.66) */
			SET_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_STS4);
			Sys_Cfg_Unlock();
		}
		return 1;
	}

}

//===========================================================================================================================
#if VECTOR_BME_CALIBRATION
/* Калибровка температуры BME280. КОНТЕКСТ: Measure Task (bme280_measure).
   Эталон temperature и флаг flag_temp задаёт COM (holding 0x002B/0x002D).
   Считает поправку = эталон - измеренное, кладёт в Config_tempcal
   (сохраняется в конфиге) и взводит SaveConfig. */
void Calib_bme280_Temp(float temperature)
{
	TEMPSENSOR_CALIB *cal = &Sns_Cfg_struct.Config_tempcal;
	float calib_t;

	if(cal->flag_temp == 0u){
		return;
	}
	cal->flag_temp = 0u;

	calib_t = cal->temperature - temperature;
	if(cal->temperature == 0.0f){
		calib_t = 0.0f;
	}

	cal->temperature_calib_offset = calib_t;

	/* Сохранить конфиг штатным писателем Measure Task (Vector_RunFlashMemory). */
	cmd_state.save_config = 1u;
}

/* Калибровка давления BME280 (аналог Calib_bme280_Temp). Эталон pressure и
   флаг flag_pressure - COM (holding 0x002E/0x0030), единицы - гПа (как
   sensors_status.Pressure). КОНТЕКСТ: Measure Task. */
void Calib_bme280_Pressure(float pressure)
{
	TEMPSENSOR_CALIB *cal = &Sns_Cfg_struct.Config_tempcal;
	float calib_p;

	if(cal->flag_pressure == 0u){
		return;
	}
	cal->flag_pressure = 0u;

	calib_p = cal->pressure - pressure;
	if(cal->pressure == 0.0f){
		calib_p = 0.0f;
	}

	cal->pressure_calib_offset = calib_p;

	cmd_state.save_config = 1u;
}
#endif /* VECTOR_BME_CALIBRATION */


#endif /* CONFIG_BME */
