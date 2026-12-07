/**
  ******************************************************************************
  * @file    Alert_vector.h
  * @brief   ЕДИНЫЙ МОДУЛЬ ИНДИКАЦИИ ПРИБОРА: реестр статусов/тревог +
  *          неблокирующий движок «свет / звук / вибро» по фазам.
  *
  *          ОБЪЕДИНЕНИЕ (указание автора: «Notify_vector и Alert_vector -
  *          первый файл избыточен, на нём включение и выключение всего»):
  *          секвенсор оповещений Notify_vector перенесён сюда целиком, файлы
  *          Notify_vector.c/.h удалены. Один модуль = ОДНО место, где
  *          решается, что сейчас звучит/светится/вибрирует и почему:
  *            ВЕРХНИЙ УРОВЕНЬ - СТАТУСЫ (реестр): признак + его индикация;
  *            НИЖНИЙ УРОВЕНЬ - ДВИЖОК: фазы, каналы, тайминги, приоритеты.
  *          API прежнего Notify_vector сохранён по смыслу, имена - Alert_*:
  *            Notify_Tick        -> Alert_IndicationTick (10 мс, LVGL Task)
  *            Notify_Start       -> Alert_Start
  *            Notify_StartEx     -> Alert_StartEx
  *            Notify_Alarm       -> Alert_Signal      (id ALERT_SIG_*)
  *            Notify_AlarmEx     -> Alert_SignalEx
  *            Notify_Stop/Busy   -> Alert_Stop/Alert_Busy
  *            NotifySeq_PowerOn  -> AlertSeq_PowerOn
  *            NOTIFY_CH_*        -> ALERT_CH_*,  NOTIFY_PRIO_* -> ALERT_PRIO_*,
  *            notify_phase_t     -> alert_phase_t, notify_seq_t -> alert_seq_t,
  *            NOTIFY_REPEAT_FOREVER -> ALERT_REPEAT_FOREVER,
  *            NOTIFY_WAIT_END    -> ALERT_WAIT_END.
  *
  *  ============================ ЧАСТЬ 1. СТАТУСЫ ============================
  *          Реестр: неподвижность, отсутствие устройств комплекта
  *          (СИЗ/ГА/браслет), «ОСТОРОЖНО! ГАЗ!», «ВСЕМ НА ВЫХОД», сообщение
  *          сервера, ошибки прибора (ST_COMMON_ERR) и разряд батареи.
  *
  *          ЗАЧЕМ ОТДЕЛЬНЫЙ СЛОЙ (требования автора):
  *            1) «нужен статус неподвижности на акселерометре» - состояние
  *               считается здесь (окно без движения -> статус -> предаварийный
  *               таймер -> инцидент на сервер);
  *            2) «индикация может быть снята нажатием кнопки, но именно
  *               ИНДИКАЦИЯ, а не сам статус; где-то кнопки будут
  *               подтверждением/квитированием» - у каждого статуса ДВА флага:
  *               status (признак, живёт пока живо условие) и indication
  *               (звуковая/световая индикация; кнопка гасит ТОЛЬКО её);
  *            3) «нет СИЗ, ГА, браслета ... индикация НЕ может быть снята
  *               вручную, прекратится когда связь восстановится или устройство
  *               удалено из настроек» - у таких статусов ack_button = 0.
  *               Состав комплекта (решение автора) берётся АВТОМАТИЧЕСКИ из
  *               MAC-таблицы BLE-модуля: Ble_ExpectedDevices() (Ble_vector.c,
  *               DevType 2/3/4) объединяется по ИЛИ с Config_common.
  *               Devices_Expected (ручная маска конфигуратора);
  *            4) «ОСТОРОЖНО! ГАЗ!» и «ВСЕМ НА ВЫХОД» - звук + ГОЛОС + свет,
  *               индикация снимается зелёной кнопкой (квитирование). У газовой
  *               тревоги ДВА источника (автор: «где-то по порогам с Ависа,
  *               где-то от сервера»): пороги своего газоанализатора Avis
  *               (Connected_device.StateErr & ALERT_GAS_THR_MASK) и команда
  *               сервера (текст Message) - учитываются раздельно (s_gas_src),
  *               на экране виден ID трекера-источника. Эвакуацию снимает
  *               сервер (бит EVACUATION), локальную тревогу «мастера» - hold_s;
  *            5) звуки автор добавит позже - индексы клипов вынесены в макросы
  *               ALERT_SND_* (Alert_vector.h, раздел КОНФИГУРАЦИЯ), сейчас
  *               ALERT_SND_NONE;
  *            6) ОШИБКИ ПРИБОРА (ST_COMMON_ERR) и БАТАРЕЯ (решение автора:
  *               «ошибки не снимаются, но свет/звук/вибро не индицируют -
  *               остаются только записи на экране; при повторном срабатывании
  *               любой из ошибок всё снова звучит и светит»): у этих статусов
  *               burst > 0 - индикация ОДНОКРАТНАЯ пачка на факте появления
  *               ошибки, дальше статус живёт молча (виден на экране), а новое
  *               срабатывание (новый бит в StateErr / новый провал напряжения)
  *               снова даёт пачку. Кнопкой не снимаются (ack_button = 0).
  *
  *          СВЯЗЬ С ДРУГИМИ СЛОЯМИ:
  *            движение/ускорение  -> lis3dh_motion_poll()/lis3dh_motion_event()
  *                                   (lis3dh.c, опрос 10 Гц из Measure Task);
  *            звук/свет/вибро     -> движок ЧАСТИ 2 этого же файла;
  *            экран               -> TFT_indicator: категория 3 очереди
  *                                   «ошибок» (Alert_Top/Alert_Name/Alert_Param),
  *                                   имена ошибок прибора - Alert_SysErrName();
  *            сервер (LoRa v4)    -> Lora_SetMotionState() (Motion: posture +
  *                                   MOTION_BIT_INACTIVE + ActivityLevel) и
  *                                   Lora_AddContainerEvent(CONTAINER_EVENT_*)
  *                                   - инцидент «Отсутствие активности» (0x10);
  *            состав комплекта    -> Ble_ExpectedDevices() (MAC-таблица,
  *                                   DevType 2/3/4) + Config_common.
  *                                   Devices_Expected (конфигуратор);
  *            downlink            -> бит ST_LORA_BIT_EVACUATION (эвакуация) и
  *                                   блок Message (п.7.1 протокола) - текст
  *                                   классифицируется здесь (Alert_LoraMessage).
  *
  *          НЕПОДВИЖНОСТЬ - как в ТЗ:
  *            - функция включается в настройках (Immobility_Enable);
  *            - нет движения Immobility_Window_s -> СТАТУС + индикация на
  *              дисплее, звук и свет;
  *            - одновременно стартует предаварийный таймер
  *              Immobility_PreAlarm_s («время начать движение или снять
  *              индикацию»);
  *            - встряхивание/начало движения в пределах таймера -> статус
  *              снимается, инцидент НЕ отправляется;
  *            - реакции нет -> инцидент «Неподвижность/Отсутствие активности»
  *              на сервер (Motion.MOTION_BIT_INACTIVE + EventLog 0x10), статус
  *              остаётся до появления движения;
  *            - индикацию можно снять вручную (квитирование) - но статус и
  *              таймер от этого НЕ останавливаются (безопасность: квитирование
  *              не отменяет инцидент).
  *
  *  ============================ ЧАСТЬ 2. ДВИЖОК =============================
  *          НЕБЛОКИРУЮЩИЙ секвенсор оповещений (порт модели Avis): в Avis
  *          включение прибора мигало вибро/светом/звуком через блокирующие
  *          Delay() (пример автора в Button_Run_Start). В RTOS так нельзя -
  *          поток LVGL Task встанет. Здесь сценарий описывается КОНСТАНТНОЙ
  *          таблицей фаз, а движок Alert_IndicationTick() (~каждые 10 мс из
  *          потока LVGL Task, main_vector.c) сам включает/выключает каналы по
  *          дедлайнам VTICK - без единой задержки в вызывающем коде.
  *
  *          Модель (указания автора: «свет, звук и вибро - отдельными фазами»,
  *          «включение - стандартный паттерн», «у тревог задаются период и число
  *          повторов»): последовательность (alert_seq_t) = массив ФАЗ; фаза =
  *          МАСКА каналов + время включения (период) + пауза + число повторов.
  *          Фазы идут строго по порядку - порядок строк таблицы и есть порядок
  *          оповещения. Маска позволяет и одновременные каналы ОДНОЙ фазой
  *          (стандартный паттерн: звук+вибро+свет стартуют вместе) - просто укажите
  *          нужные биты через «|» (см. AlertSeq_PowerOn).
  *
  *          Каналы (alert_ch_t - БИТОВАЯ МАСКА, сочетаются через «|»):
  *            ALERT_CH_LED1  0x01 - ALARM_LED_1 (PA11, SET_ON/SET_OFF);
  *            ALERT_CH_LED2  0x02 - ALARM_LED_2 (PA12);
  *            ALERT_CH_VIBRO 0x04 - хуки Vibro_On()/Vibro_Off() (vector_macros,
  *                                 weak-заглушки; когда мотор будет разведён -
  *                                 заменить тело, пример Avis TMR4 CH1 в
  *                                 комментарии vector_macros.c);
  *            ALERT_CH_BEEP  0x08 - audio_beep(): писк 240 мс из КОНСТ-массива
  *                                 во ВНУТРЕННЕЙ flash (audio_beep.c). Не
  *                                 зависит от внешней SPI-flash - поэтому он
  *                                 и для включения прибора, и тон тревог по
  *                                 умолчанию;
  *            ALERT_CH_SOUND 0x10 - audio_play_now(sound_idx): клип образа
  *                                 внешней flash (SND_* из audio_ids.h),
  *                                 звуковой индекс фазы - поле sound_idx.
  *
  *          Тайминги фазы:
  *            t_on_ms  - период: сколько каналы включены; для BEEP/SOUND
  *                       допустимо ALERT_WAIT_END (0xFFFF) = «ждать конец
  *                       воспроизведения» (audio_is_busy()), с защитной
  *                       выдержкой ALERT_WAIT_GRACE_MS на старт очереди плеера;
  *            t_off_ms - пауза после выключения (0 = сразу следующая фаза);
  *            repeats  - сколько раз повторить фазу ВКЛ/ВЫКЛ (0 и 1 = один раз);
  *            blink    - 1 = «мигать» светодиодами фазы с периодом
  *                       ALERT_BLINK_PERIOD_MS (100 мс, ритм SET_TGL из
  *                       LedSoundVibroPlay Avis) вместо ровного света;
  *            sound_idx- клип SND_* для канала SOUND (остальным каналам
  *                       безразличен: для BEEP индекс НЕ используется).
  *
  *          Повторы ВСЕЙ последовательности: поле count сценария
  *          (0 = ALERT_REPEAT_FOREVER - крутить до Alert_Stop()/вытеснения,
  *          как прежний loop=1 для тревог; 1 = один прогон). Для статусов
  *          период/пауза/мигание/повторы берутся из таблицы s_desc, для
  *          разовых сигналов - из вызова Alert_SignalEx() (значения 0 =
  *          «взять из таблицы s_sig_tab», а она - порт индикации Avis:
  *          LedSoundVibroPlay(id, pulse, pause, blink, block_sound, block_led,
  *          test_sound), единицы pulse/pause - 100 мс).
  *
  *          Приоритеты: Alert_Start() новой последовательности С ПРАВОМ на
  *          вытеснение: если уже идёт seq с prio ВЫШЕ - новая отклоняется
  *          (возврат из Tick в лог); равный/больший prio - текущая гасится
  *          (каналы выключаются) и начинается новая. Тревога (ALERT_PRIO_ALARM)
  *          вытеснит сервисные писки (ALERT_PRIO_UI).
  *
  *          ПОТОКИ: Alert_IndicationTick() - ТОЛЬКО поток LVGL Task
  *          (единственный владелец движка). Alert_Tick() (реестр статусов) -
  *          Measure Task, 100 мс. Alert_Start/StartEx/Signal/SignalEx/Stop,
  *          Alert_Set/Clear/AckButton - ИЗ ЛЮБОГО потока (пишут только
  *          volatile-запрос; движок подхватит его в ближайший Tick, т.е.
  *          старт/стоп с точностью ~10 мс). Из ISR не звать.
  *
  *          Память: статикой ~120 байт; таблицы сценариев и статусов - const
  *          во flash.
  ******************************************************************************
  */
#ifndef ALERT_VECTOR_H
#define ALERT_VECTOR_H

#include <stdint.h>
#include "config_device.h"   /* CONFIG_LORA / CONFIG_BLE / CONFIG_LIS3DH */

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 *          КОНФИГУРАЦИЯ СТАТУСОВ И ТРЕВОГ (перенесено из vector_config.h)
 *          Значения по умолчанию; рабочие (настраиваемые) поля лежат в
 *          Sns_Cfg_struct.Config_common (Immobility_*, Devices_Expected,
 *          Alert_Flags). Описание модели - в шапке файла и ЧАСТИ 1.
 * ============================================================================ */

/* --- СТАТУСЫ И ТРЕВОГИ (Alert_vector.c) ----------------------------------
 *  Неподвижность (обездвиженность), отсутствие устройств комплекта
 *  (СИЗ/ГА/браслет), «ОСТОРОЖНО! ГАЗ!», «ВСЕМ НА ВЫХОД», сообщение сервера.
 *  Модель: СТАТУС (признак) и ИНДИКАЦИЯ (звук/свет/вибро) - РАЗНЫЕ сущности:
 *  зелёная кнопка гасит индикацию (квитирование), статус живёт, пока живо
 *  условие (движение не появилось / связь не восстановилась / сервер не снял
 *  бит). Значения по умолчанию - здесь; рабочие (настраиваемые) лежат в
 *  Sns_Cfg_struct.Config_common (Immobility_*, Devices_Expected, Alert_Flags),
 *  макросы ниже - только то, что НЕ меняется с сервера/меню.                 */
#ifndef ALERT_TICK_MS
#define ALERT_TICK_MS                    100u  /* период Alert_Tick, мс      */
#endif

/* Опрос акселерометра на движение: генераторы прерываний LIS3DH заняты
   (INT1 - 6D-ориентация экрана, INT2 - free-fall), поэтому движение ловим
   ОПРОСОМ из Measure Task (владелец I2C1) с периодом 100 мс - резко
   встряхнутый трекер даёт 2..3 g и гарантированно попадает в выборку.      */
#ifndef ALERT_MOTION_POLL_MS
#define ALERT_MOTION_POLL_MS             100u
#endif

/* Порог движения по умолчанию, мг (для Config_common.Immobility_Ths_mg,
   когда в конфиге 0). Акселерометр в HR-режиме, шкала +-4g: шаг 32 мг.     */
#ifndef ALERT_MOTION_THS_MG_DEF
#define ALERT_MOTION_THS_MG_DEF          250u
#endif

/* Значения по умолчанию для настроек неподвижности (DefaultConfig):
   окно без движения -> статус; предаварийный таймер -> инцидент на сервер. */
#ifndef ALERT_IMMOB_WINDOW_S_DEF
#define ALERT_IMMOB_WINDOW_S_DEF         120u  /* 2 мин без движения         */
#endif
#ifndef ALERT_IMMOB_PREALARM_S_DEF
#define ALERT_IMMOB_PREALARM_S_DEF       60u   /* 1 мин на реакцию сотрудника*/
#endif
#ifndef ALERT_IMMOB_ENABLE_DEF
#define ALERT_IMMOB_ENABLE_DEF           1u    /* функция включена с завода  */
#endif

/* Маска ожидаемых устройств комплекта по умолчанию (DefaultConfig).
   Решение автора: состав комплекта берётся АВТОМАТИЧЕСКИ из MAC-таблицы
   BLE-модуля (MACSET/MSDGETALL, DevType: 2 = СИЗ, 3 = браслет, 4 = AVIS) -
   её возвращает Ble_ExpectedDevices() (Ble_vector.c) и Alert_vector.c
   объединяет с этим полем по ИЛИ. Поле - РУЧНОЕ дополнение/переопределение
   (конфигуратор), дефолт 0 = ничего не ждём, пока таблица не прочитана:
   ложных «нет СИЗ/ГА/браслета» не будет. Биты - ALERT_DEV_EXPECT_*.       */
#ifndef ALERT_DEVICES_EXPECTED_DEF
#define ALERT_DEVICES_EXPECTED_DEF       0x0000u
#endif

/* Свежесть данных BLE-телеметрии для статуса «нет X»: берём TTL протокола
   (Ble_telemetry считается свежей BLE_TELEMETRY_TTL_MS = 5 мин).           */
#ifndef ALERT_DEV_STALE_MS
#define ALERT_DEV_STALE_MS               300000u
#endif

/* «Зелёная кнопка» квитирования: номер кнопки прибора (1..3). Автор:
   «Индикация может быть снята вручную нажатием на зеленую кнопку на
   трекере» - какая из трёх кнопок зелёная, УТОЧНИТЬ (пока Button1: она же
   зеркалится в button_sos, LONG не занят в навигации).                     */
#ifndef ALERT_ACK_BUTTON
#define ALERT_ACK_BUTTON                 1u
#endif

/* Маркеры классификации текста downlink-сообщения (LoRa v4 п.7.1: сервер
   шлёт свободный текст CP1251 из каталога PTS). Совпал маркер -> статус с
   голосом; не совпал -> ALERT_MESSAGE (сигнал сообщения).                  */
#define ALERT_MSG_MARK_GAS               "ОСТОРОЖНО! ГАЗ"
#define ALERT_MSG_MARK_EVACUATION        "ВСЕМ НА ВЫХОД"
#define ALERT_MSG_MARK_ID                "ID"       /* «... ID 123» -> параметр */

/* --- ЗВУКИ ТРЕВОГ: КАРТА РОЛЕЙ (автор добавит клипы позже) -----------------
 *  Сейчас голоса НЕТ: ALERT_SND_NONE = 0xFFFF, и Alert_vector.c не выставляет
 *  бит NOTIFY_CH_SOUND - индикация идёт писком BEEP (внутренняя flash, доступен
 *  всегда) + свет/вибро. Как только клипы появятся, голос включится сам:
 *  достаточно заменить ALERT_SND_NONE на индекс клипа (notify_phase_t.sound_idx
 *  - это номер SND_* из audio_ids.h, его играет audio_play_now()).
 *
 *  5 ролей из списка автора и рекомендуемые имена файлов (порядок в команде
 *  сборки задаёт номера SND_*, поэтому имена - заодно и порядок):
 *    роль                     макрос                 файл в tools/
 *    1 «Внимание, загазованность»  ALERT_SND_GAS        alert_gas.wav
 *    2 «Внимание, всем на выход»   ALERT_SND_EVACUATION alert_evacuation.wav
 *    3 сигнал тревоги (период.)    ALERT_SND_ALARM      alert_alarm.wav
 *    4 сигнал сообщения            ALERT_SND_MESSAGE    alert_message.wav
 *    5 сигнал звонка               ALERT_SND_RING       alert_ring.wav
 *
 *  ПОРЯДОК ПОДКЛЮЧЕНИЯ (audio_ids.h СОЗДАЁТСЯ СКРИПТОМ - руками не править):
 *    1. положить 5 wav в tools/ (рядом с имеющимися);
 *    2. python tools\pack_sounds.py tools\*.wav --out tools\sounds.bin
 *       -> пересоберётся tools/sounds.bin (+ .manifest.txt) и ПЕРЕГЕНЕРИРУЕТСЯ
 *       Core/VectorLib/Src/Audio/Inc/audio_ids.h с SND_ALERT_GAS и т.д.;
 *    3. в ЭТОМ файле заменить ALERT_SND_NONE на имена из нового audio_ids.h:
 *         #define ALERT_SND_GAS        SND_ALERT_GAS
 *         #define ALERT_SND_EVACUATION SND_ALERT_EVACUATION
 *         #define ALERT_SND_ALARM      SND_ALERT_ALARM
 *         #define ALERT_SND_MESSAGE    SND_ALERT_MESSAGE
 *         #define ALERT_SND_RING       SND_ALERT_RING
 *    4. прошить новый sounds.bin во внешнюю flash (иначе плеер сыграет клип с
 *       прошлым содержимым образа - номера разъедутся).
 *  Никаких правок Alert_vector.c не требуется: таблица статусов
 *  s_desc[] уже ссылается на эти макросы.                                    */
#define ALERT_SND_NONE                   (0xFFFFu)
#ifndef ALERT_SND_GAS
#define ALERT_SND_GAS                    ALERT_SND_NONE  /* «Внимание, загазованность» */
#endif
#ifndef ALERT_SND_EVACUATION
#define ALERT_SND_EVACUATION             ALERT_SND_NONE  /* «Внимание, всем на выход»  */
#endif
#ifndef ALERT_SND_ALARM
#define ALERT_SND_ALARM                  ALERT_SND_NONE  /* сигнал тревоги (период.)   */
#endif
#ifndef ALERT_SND_MESSAGE
#define ALERT_SND_MESSAGE                ALERT_SND_NONE  /* сигнал сообщения           */
#endif
#ifndef ALERT_SND_RING
#define ALERT_SND_RING                   ALERT_SND_NONE  /* сигнал звонка              */
#endif

/* Период/пауза индикации тревог, мс (как у LedSoundVibroPlay Avis - там
   единицы 100 мс: 10/5 = 1 с период, 0.5 с пауза).                         */
#ifndef ALERT_PERIOD_ALARM_MS
#define ALERT_PERIOD_ALARM_MS            1000u
#endif
#ifndef ALERT_PAUSE_ALARM_MS
#define ALERT_PAUSE_ALARM_MS             500u
#endif
#ifndef ALERT_PERIOD_GAS_MS
#define ALERT_PERIOD_GAS_MS              600u   /* «ОСТОРОЖНО! ГАЗ!» - чаще  */
#endif
#ifndef ALERT_PAUSE_GAS_MS
#define ALERT_PAUSE_GAS_MS               400u
#endif
#ifndef ALERT_PERIOD_EVAC_MS
#define ALERT_PERIOD_EVAC_MS             1000u  /* «ВСЕМ НА ВЫХОД»           */
#endif
#ifndef ALERT_PAUSE_EVAC_MS
#define ALERT_PAUSE_EVAC_MS              300u
#endif
#ifndef ALERT_PERIOD_IMMOB_MS
#define ALERT_PERIOD_IMMOB_MS            500u   /* неподвижность             */
#endif
#ifndef ALERT_PAUSE_IMMOB_MS
#define ALERT_PAUSE_IMMOB_MS             500u
#endif
#ifndef ALERT_PERIOD_DEVICE_MS
#define ALERT_PERIOD_DEVICE_MS           200u   /* нет СИЗ/ГА/браслета       */
#endif
#ifndef ALERT_PAUSE_DEVICE_MS
#define ALERT_PAUSE_DEVICE_MS            300u
#endif
#ifndef ALERT_PERIOD_MSG_MS
#define ALERT_PERIOD_MSG_MS              300u   /* сигнал сообщения          */
#endif
#ifndef ALERT_PAUSE_MSG_MS
#define ALERT_PAUSE_MSG_MS               700u
#endif

/* ОДНОКРАТНЫЕ пачки индикации (колонка burst таблицы s_desc, Alert_vector.c).
   Решение автора по ошибкам прибора и батарее: «ошибки не снимаются, но свет,
   звук и вибро не индицируют - остаются только записи на экране; при повторном
   срабатывании любой из ошибок всё снова звучит и светит». Поэтому:
     burst = 0 - индикация НЕПРЕРЫВНАЯ (газ, эвакуация, неподвижность,
                 «нет СИЗ/ГА/браслета», сообщение): идёт, пока статус активен
                 и не квитирован зелёной кнопкой;
     burst = N - ОДНА пачка из N повторов фазы на факте ПОЯВЛЕНИЯ условия,
                 затем статус молчит и остаётся записью на экране. Новое
                 срабатывание (новый бит ошибки, новый провал напряжения ниже
                 порога) снова даёт пачку.                                    */
#ifndef ALERT_BURST_ERR
#define ALERT_BURST_ERR                  2u    /* ошибка прибора: 2 пика      */
#endif
#ifndef ALERT_BURST_BATLOW
#define ALERT_BURST_BATLOW               2u    /* низкий заряд                */
#endif
#ifndef ALERT_BURST_BATCRIT
#define ALERT_BURST_BATCRIT              3u    /* критический разряд - чаще   */
#endif
#ifndef ALERT_PERIOD_ERR_MS
#define ALERT_PERIOD_ERR_MS              1000u /* ошибка прибора (Avis 10/5)  */
#endif
#ifndef ALERT_PAUSE_ERR_MS
#define ALERT_PAUSE_ERR_MS               500u
#endif
#ifndef ALERT_PERIOD_BATLOW_MS
#define ALERT_PERIOD_BATLOW_MS           200u  /* низкий заряд (Avis 2/3)     */
#endif
#ifndef ALERT_PAUSE_BATLOW_MS
#define ALERT_PAUSE_BATLOW_MS            60000u /* низкий заряд: пауза 60 с (автор) */
#endif
#ifndef ALERT_PERIOD_BATCRIT_MS
#define ALERT_PERIOD_BATCRIT_MS          200u  /* критический разряд          */
#endif
#ifndef ALERT_PAUSE_BATCRIT_MS
#define ALERT_PAUSE_BATCRIT_MS           200u
#endif

/* Газовая тревога по КАНАЛАМ газоанализатора (patch_4, требование автора):
   биты 0..5 ST_GA_ERR ЛЮБОГО канала Sensor[i].StateErr (Порог 1/2/3, STEL,
   TWA, Превышение диапазона) -> ALERT_GAS_ALARM. Бит 6 (SENSOR_FAILED) ->
   отдельный ALERT_GA_SENSOR_FAIL, биты 7+ не индицируем. Смотрим ПО КАНАЛАМ,
   а не по своду Connected_device.StateErr: свод (ERROR_MASK_ST_1) смешивает
   пороги с ошибками калибровки - была бы ложная тревога.                   */
#ifndef ALERT_GAS_THR_MASK
#define ALERT_GAS_THR_MASK               0x003Fu
#endif

/* АВТООЧИСТКА статусов с одноразовым источником (колонка hold_s в таблице
   s_desc): пока условие подтверждается, Alert_Set() обновляет метку времени,
   поэтому статус живёт; как только подтверждения нет hold_s секунд - гаснет.
     - газ (ALERT_GAS_HOLD_S): сервер шлёт сообщение, пока не получит MsgAck,
       затем статус держится 5 мин и снимается. Локальные пороги Avis снимают
       его СРАЗУ, как только концентрация вернулась в норму (источник
       отслеживается отдельно, серверную тревогу локальный сброс не гасит);
     - эвакуация (ALERT_EVAC_HOLD_S): снимает сервер (бит EVACUATION в
       ControlLora16 обновляет метку каждую секунду), а локальную тревогу
       режима «мастер» гасим через 10 мин;
     - сообщение (ALERT_MSG_HOLD_S): сигнал сообщения длится минуту, сам текст
       остаётся доступен (Alert_MessageText) для экрана сообщения.           */
#ifndef ALERT_GAS_HOLD_S
#define ALERT_GAS_HOLD_S                 300u
#endif
#ifndef ALERT_EVAC_HOLD_S
#define ALERT_EVAC_HOLD_S                600u
#endif
#ifndef ALERT_MSG_HOLD_S
#define ALERT_MSG_HOLD_S                 60u
#endif

/* Длина текста сообщения сервера в RAM (байт, UTF-8 после конверсии
   CP1251 -> до 2 байт на символ). LORA_MESSAGE_MAX_LEN протокола = 237.    */
#ifndef ALERT_MSG_UTF8_LEN
#define ALERT_MSG_UTF8_LEN               96u
#endif

/* Хранилище текстовых сообщений сервера (кольцо в RAM): сколько ПОСЛЕДНИХ
   сообщений держим, чтобы окно чата показало ИХ НЕСКОЛЬКО - требование автора:
   «таких записей может быть несколько приходить, пока мы не зайдём, не
   прочитаем и не подтвердим что прочитали». Кольцо СТАТИЧЕСКОЕ (без malloc):
   при переполнении вытесняется САМОЕ СТАРОЕ. Каждая запись - фиксированный
   буфер текста (alert_msg_t), запись/чтение под критической секцией.         */
#ifndef ALERT_MSG_STORE_COUNT
#define ALERT_MSG_STORE_COUNT            8u
#endif

/* Запись хранилища сообщения сервера: время приёма + MsgSeq + текст (UTF-8).
   Текст - массив ФИКСИРОВАННОЙ длины (не указатель): статическая память,
   безопасное копирование под критической секцией (TX_DISABLE) и вывод на экран. */
typedef struct
{
  uint32_t time;                    /* время приёма, unix-секунды (UTC)        */
  uint8_t  seq;                     /* MsgSeq протокола (LoRa v4 п.7.1)        */
  char     text[ALERT_MSG_UTF8_LEN];/* текст сообщения в UTF-8 (для LVGL)       */
} alert_msg_t;

/* --- БАТАРЕЯ: статусы низкого и критического заряда -----------------------
 * Решение автора: Alert_vector.c сам считает уровни по напряжению MAX17048
 * (sensors_status.battery_charge_volt, мВ) и порогам конфига BAT_LIM_1 (низкий)
 * / BAT_LIM_2 (критический) - машина состояний батареи Battery_System()
 * в main_vector.c пока weak-заглушка, и биты StateErr никто не взводил. Alert
 * заодно ЗЕРКАЛИТ биты CRITICAL_LOW_BATTERY / CRITICAL_BATTERY в
 * Config_common.StateErr (под Sys_Cfg_Lock/Unlock), чтобы их видели экран
 * (категория 1 очереди ошибок TFT_indicator.c) и сервер.
 * Гистерезис: статус снимается, когда напряжение поднялось выше порога на
 * ALERT_BAT_HYST_MV, иначе на границе порога статус дребезжал бы и каждая
 * «пилка» звучала новой пачкой. Во время зарядки (ST_COMMON_BIT_BAT_CHARGE)
 * статусы не взводятся: низкий заряд на зарядке - штатная ситуация.          */
#ifndef ALERT_BAT_HYST_MV
#define ALERT_BAT_HYST_MV                50u
#endif

/* ============================================================================
 *                 ЧАСТЬ 2 (нижний уровень): ДВИЖОК ИНДИКАЦИИ
 * ============================================================================ */

/* «Ждать конец воспроизведения» вместо таймера (только для BEEP/SOUND) и
   защитная выдержка на старт очереди плеера.                                */
#define ALERT_WAIT_END           ((uint16_t)0xFFFFu)
#define ALERT_WAIT_GRACE_MS      (80u)

/* Период мигания LED фазы blink=1 (ритм SET_TGL в LedSoundVibroPlay Avis:
   переключение каждые 100 мс - тик их Indication()).                        */
#define ALERT_BLINK_PERIOD_MS    (100u)


/* Повторы ВСЕЙ последовательности: 0 = вечно (до Alert_Stop/вытеснения).     */
#define ALERT_REPEAT_FOREVER     (0u)

/* Приоритеты последовательностей (больший вытесняет меньший/равный).        */
#define ALERT_PRIO_SERVICE       (0u)   /* фоновые/сервисные                   */
#define ALERT_PRIO_UI            (1u)   /* действия пользователя (включение)   */
#define ALERT_PRIO_ALARM         (2u)   /* тревоги (газ, SOS, батарея)         */

/* Каналы фазы - БИТОВАЯ МАСКА: каналы одной фазы стартуют одновременно
   (Avis LedSoundVibroPlay: SOUND_ON+VIBRO_ON+LED в одном такте).            */
typedef enum
{
  ALERT_CH_LED1  = 0x01,   /* ALARM_LED_1 (PA11)                            */
  ALERT_CH_LED2  = 0x02,   /* ALARM_LED_2 (PA12)                            */
  ALERT_CH_VIBRO = 0x04,   /* Vibro_On/Off (хук vector_macros, weak)        */
  ALERT_CH_BEEP  = 0x08,   /* audio_beep(): 400 мс, внутренняя flash        */
  ALERT_CH_SOUND = 0x10    /* audio_play_now(sound_idx): клип образа (SND_*)*/
} alert_ch_t;


/* Одна фаза: МАСКА каналов + период (ВКЛ) + пауза + повторы. Примеры:
     { ALERT_CH_VIBRO, 500u, 200u, 1u, 0u, 0u }  - вибро 0.5 с, пауза 0.2 с;
     { (uint8_t)(ALERT_CH_BEEP | ALERT_CH_LED1),
       200u, 200u, 1u, 0u, 0u }                   - писк+LED1 ОДНОВРЕМЕННО
                                                    (как «короткий сигнал»
                                                    включения в Avis);
     { ALERT_CH_SOUND, ALERT_WAIT_END, 0u, 1u, 0u, SND_KOLOKOL_1 }
                                                  - голос/звук из образа,
                                                    ждать конец клипа.        */
typedef struct
{
  uint8_t  ch;          /* маска alert_ch_t (LED1|LED2|VIBRO|BEEP|SOUND)     */
  uint16_t t_on_ms;     /* период включения; ALERT_WAIT_END - ждать плеер    */
  uint16_t t_off_ms;    /* пауза после выключения (0 = без паузы)            */
  uint8_t  repeats;     /* повторов фазы ВКЛ/ВЫКЛ (0 и 1 = один раз)         */
  uint8_t  blink;       /* 1 = мигать LED-битами фазы (100 мс), а не светить */
  uint16_t sound_idx;   /* для бита CH_SOUND: SND_* (audio_ids.h); прочим - 0*/
} alert_phase_t;

/* Последовательность фаз (сценарий оповещения). count - сколько раз прогнать
   ВСЮ последовательность: ALERT_REPEAT_FOREVER (0) = до Alert_Stop() /
   вытеснения (тревога до подтверждения); 1 = один прогон.                    */
typedef struct
{
  const alert_phase_t *ph;   /* таблица фаз (const, во flash)                */
  uint8_t  n;                /* число фаз (>=1)                              */
  uint8_t  prio;             /* ALERT_PRIO_*                                 */
  uint8_t  count;            /* повторов всей последовательности (0 = вечно) */
} alert_seq_t;

/* Готовый сценарий включения прибора (порт Button_Run_Start из Avis).        */
extern const alert_seq_t AlertSeq_PowerOn;
extern const alert_seq_t AlertSeq_CountdownFinal;  /* финальный звук отсчёта */

/* --- API движка -----------------------------------------------------------*/
/* Запрос старта сценария: любой поток; старт в ближайший Alert_IndicationTick
   (~10 мс); prio решает, вытеснит ли текущую.                              */
void    Alert_Start(const alert_seq_t *seq);
/* То же, но с ЗАДАВАЕМЫМИ периодом/паузой/повторами первой фазы и числом
   прогонов (0 в period/pause/repeats = значение из таблицы; 0 в count =
   ALERT_REPEAT_FOREVER).                                                    */
void    Alert_StartEx(const alert_seq_t *seq,
                      uint16_t period_ms,  /* 0 = t_on_ms из таблицы         */
                      uint16_t pause_ms,   /* 0 = t_off_ms из таблицы        */
                      uint8_t  repeats,    /* 0 = repeats из таблицы         */
                      uint8_t  count);     /* 0 = ВЕЧНО (до Alert_Stop)      */
void    Alert_Stop(void);                  /* запрос стопа: любой поток;
                                              каналы погасятся в Tick        */
uint8_t Alert_Busy(void);                  /* 1 = что-то идёт/запрошено      */
/* Движок: поток LVGL Task ~10 мс (был Notify_Tick).                        */
void    Alert_IndicationTick(void);

/* ============================================================================
 *                 ЧАСТЬ 1 (верхний уровень): РЕЕСТР СТАТУСОВ
 * ============================================================================ */

/* Идентификаторы статусов/тревог. Порядок = приоритет показа на экране и
   перехвата индикации (чем МЕНЬШЕ номер, тем выше приоритет): сначала угроза
   жизни (газ, эвакуация, неподвижность), затем комплект (нет ГА/СИЗ/браслета),
   затем прибор (критический разряд, ошибки модулей, низкий заряд), затем
   сообщение.                                                                */
typedef enum
{
  ALERT_NONE = 0,
  /* ТЕСТОВОЕ ВОСПРОИЗВЕДЕНИЕ (Modbus 0x0060.. / меню). Стоит ПЕРВЫМ после
     NONE = высший приоритет: вытесняет любую индикацию, включая SOS и
     отсчёт выключения. Если это нежелательно - перенеси строку ниже
     ALERT_IMMOBILITY, тогда тревоги жизни останутся выше теста.          */
  ALERT_SOUND_TEST,
  /* ПРИОРИТЕТ = порядок в enum (alert_top_indication идёт от младшего id):
     отсчёт выключения/включения — высший (таймер действия пользователя,
     не должен прерываться серверными тревогами) -> SOS -> SOS группы ->
     эвакуация -> газ -> неподвижность -> комплект (нет ГА/СИЗ/браслета)
     -> отказ сенсора ГА -> прибор (крит. разряд, ошибки, низкий заряд)
     -> сообщение.                                                          */
  ALERT_SHUTDOWN,         /* обратный отсчёт выключения (удержание кнопки) */
  ALERT_SOS_COUNTDOWN,    /* обратный отсчёт SOS (удержание кнопки)        */
  ALERT_SOS,              /* SOS свой (кнопка, бит SOS в StateErr)              */
  ALERT_SOS_GROUP,        /* SOS группы (от сервера, бит SOS_GROUP)             */
  ALERT_EVACUATION,       /* «ВСЕМ НА ВЫХОД» (бит EVACUATION от сервера)        */
  ALERT_GAS_ALARM,        /* «ОСТОРОЖНО! ГАЗ!» (пороги Avis или сервер, ID) */
  ALERT_IMMOBILITY,       /* «Неподвижность/Отсутствие активности»          */
  ALERT_NO_GAS,           /* нет газоанализатора (ГА) в комплекте           */
  ALERT_NO_PPE,           /* нет СИЗ                                        */
  ALERT_NO_BRACELET,      /* нет браслета (пульсометра)                     */
  ALERT_GA_SENSOR_FAIL,   /* отказ сенсора ГА (бит 6 ST_GA_ERR канала)      */
  ALERT_BATTERY_CRIT,     /* критический разряд батареи                     */
  ALERT_DEVICE_ERROR,     /* ошибка прибора (модули), param = бит StateErr  */
  ALERT_BATTERY_LOW,      /* низкий заряд АКБ                               */
  ALERT_MESSAGE,          /* текстовое сообщение сервера (Message, п.7.1)   */
  ALERT_ID_COUNT
} alert_id_t;

/* Биты маски ожидаемых устройств: статус «нет X» взводится ТОЛЬКО если
   устройство ожидается. Маска = Config_common.Devices_Expected (конфигуратор)
   ИЛИ Ble_ExpectedDevices() (MAC-таблица BLE-модуля, DevType 2/3/4 - решение
   автора «автоматически по MAC-таблице»). Снятие статуса - связь
   восстановилась (данные свежие) ИЛИ устройство удалено из таблицы/настроек
   (бит сброшен) - требование автора п.3.                                    */
#define ALERT_DEV_EXPECT_PPE       (0x0001u)
#define ALERT_DEV_EXPECT_GAS       (0x0002u)
#define ALERT_DEV_EXPECT_BRACELET  (0x0004u)

/* Биты Config_common.Alert_Flags.                                           */
#define ALERT_CFG_MASTER           (0x0001u)  /* трекер-«мастер»: может сам
                                                  отправить «ВСЕМ НА ВЫХОД» */
#define ALERT_CFG_IMMOB_SOUND      (0x0002u)  /* звук при неподвижности
                                                  (0 = только свет/вибро)   */

/* Severity инцидента LoRa (п.4.8 протокола v4).                              */
#define ALERT_SEV_INFO             (0u)
#define ALERT_SEV_WARNING          (1u)
#define ALERT_SEV_CRITICAL         (2u)

/* ---------------------------------------------------------------------------
 * API реестра
 * -------------------------------------------------------------------------*/

/* Сброс реестра И движка. КОНТЕКСТ: Measure Task (Vector_Run_Pre_Init), до
   первого Alert_Tick()/Alert_IndicationTick().                              */
void Alert_Init(void);

/* Взвести/снять СТАТУС (индикация стартует сама в Alert_Tick). Пока условие
   подтверждается, Alert_Set() можно звать периодически - она обновляет метку
   времени (по ней работает автоочистка hold_s), индикацию НЕ перезапуская.
   КОНТЕКСТ: любой поток.                                                    */
void Alert_Set(alert_id_t id);
void Alert_Clear(alert_id_t id);

/* 1 = статус активен; 1 = индикация статуса сейчас идёт (не квитирована и не
   отработала свою однократную пачку).                                       */
uint8_t Alert_IsActive(alert_id_t id);
uint8_t Alert_Indication(alert_id_t id);

/* Квитирование ЗЕЛЁНОЙ кнопкой: гасит индикацию активного статуса с
   ack_button = 1 (сам статус и его таймеры НЕ трогаются). Возврат: id
   квитированного статуса или ALERT_NONE (нечего квитировать - жест уходит в
   навигацию меню). КОНТЕКСТ: поток LVGL Task (Menu_Run).                    */
uint8_t Alert_AckButton(void);

/* Нажатие любой кнопки во время звукового оповещения: заглушить звук и
   заблокировать чтение клипов образа из внешней flash до конца оповещения
   (защёлка снимается в seq_halt - по завершении или смене приоритета).
   Статусы и их таймеры не трогаются. Возврат: 1 = звук был заглушён,
   0 = звукового оповещения сейчас нет (жест остаётся навигации меню).
   КОНТЕКСТ: поток LVGL Task (Menu_Run -> decode_button).                    */
uint8_t Alert_ButtonSoundMute(void);

/* «ОСТОРОЖНО! ГАЗ!» с ID трекера-источника (требование автора п.4: на
   дисплее виден ID сотрудника, у которого сработал газоанализатор).
   Источники: пороги своего Avis (внутренний gas_local_tick, ID = свой) и
   сообщение сервера (Alert_LoraMessage, ID из текста «... ID 1234»).
   voice_text - не нужен: голосовой клип берётся из ALERT_SND_GAS.           */
void Alert_GasAlarm(uint16_t source_tracker_id);

/* Текстовое сообщение сервера (блок Message, LoRa v4 п.7.1): текст CP1251
   конвертируется в UTF-8 для LVGL и классифицируется - «ОСТОРОЖНО! ГАЗ!» /
   «ВСЕМ НА ВЫХОД» поднимают соответствующий статус (с голосом), прочее -
   ALERT_MESSAGE (сигнал сообщения). seq нужен для квитирования доставки
   (MsgAck) и отсечения дублей. Возврат: id поднятого статуса.               */
uint8_t Alert_LoraMessage(const uint8_t *text_cp1251, uint8_t len, uint8_t seq);

/* «ВСЕМ НА ВЫХОД» С САМОГО трекера (режим «мастер», ALERT_CFG_MASTER):
   взводит локальный статус и, при CONFIG_LORA, ставит бит
   ST_LORA_BIT_EVACUATION в ControlLora16 (сервер разносит остальным).
   Возврат: 1 = отправлено/взведено, 0 = режим мастера выключен.             */
uint8_t Alert_SendEvacuation(void);

/* Движок реестра: периодика ALERT_TICK_MS (100 мс) из Measure Task. Внутри:
   разбор событий движения и downlink-сообщения LoRa; раз в секунду - счёт
   неподвижности (окно + предаварийный таймер + инцидент), газовые пороги
   своего Avis, свежесть устройств комплекта (СИЗ/ГА/браслет), ошибки прибора
   и батарея, автоочистка статусов с одноразовым источником (hold_s), зеркало
   бита эвакуации и синхронизация Motion-блока LoRa; каждый такт - арбитраж
   индикации (один лидер) через движок ЧАСТИ 2.                              */
void Alert_Tick(void);

/* Экран/диагностика.                                                        */
alert_id_t  Alert_Top(void);            /* приоритетный активный статус      */
const char *Alert_Name(alert_id_t id);  /* ключ i18n (RU-литерал)            */
uint16_t    Alert_Param(alert_id_t id); /* GAS: ID трекера; MESSAGE: MsgSeq;
                                           DEVICE_ERROR: номер бита StateErr */
/* Подробное имя для статуса с параметром: ALERT_DEVICE_ERROR -> имя конкретной
   ошибки («Ошибка BLE»), иначе пустая строка. Ключ i18n.                    */
const char *Alert_ParamText(alert_id_t id);
/* Имя ошибки прибора по номеру бита Config_common.StateErr (enum ST_COMMON_ERR)
   - ЕДИНСТВЕННЫЙ источник имён: его использует и слой экрана
   (TFT_indicator.c, категория 1 очереди ошибок), и лог. Вне диапазона/пустое
   имя -> "" (такой бит на экране не показывается). Ключ i18n.               */
const char *Alert_SysErrName(uint8_t bit);
const char *Alert_MessageText(void);    /* UTF-8 текст ПОСЛЕДНЕГО сообщения  */

/* --- ХРАНИЛИЩЕ ТЕКСТОВЫХ СООБЩЕНИЙ СЕРВЕРА (экран «Сообщения»/чат) ---------
 * Кольцо из ALERT_MSG_STORE_COUNT записей (статика, без malloc). Статус
 * ALERT_MESSAGE = «есть НЕПРОЧИТАННЫЕ текстовые сообщения»: сам ТЕКСТ виден
 * ТОЛЬКО в окне чата (в очереди ошибок экрана - статус «Текстовое сообщение»,
 * а не текст - требование автора). Статус снимается при ВХОДЕ в чат
 * (Alert_MessageMarkRead), который заодно помечает LoRa на отправку MsgAck
 * («сообщение прочитано»). КОНТЕКСТ: любые потоки (критические секции).      */
uint8_t     Alert_MessageCount(void);                          /* сколько записей  */
/* Снимок кольца для экрана: копия до max записей в порядке «старое -> новое».
   Возврат - сколько записей скопировано. КОНТЕКСТ: поток LVGL Task.         */
uint8_t     Alert_MessageSnapshot(alert_msg_t *out, uint8_t max);
/* ВХОД в чат: снять статус ALERT_MESSAGE (индикация + запись в очереди ошибок)
   и пометить LoRa на отправку подтверждения прочтения (MsgAck). Сами записи
   кольца остаются на экране. КОНТЕКСТ: поток LVGL Task.                      */
void        Alert_MessageMarkRead(void);
/* Очистить кольцо сообщений (подтверждение прочтения). КОНТЕКСТ: любой поток. */
void        Alert_MessageClear(void);

uint8_t     Alert_AnyActive(void);      /* 1 = есть активные статусы         */

/* ===========================================================================
 * ТЕСТОВОЕ ВОСПРОИЗВЕДЕНИЕ - единый управляющий блок.
 * Заявка пишется из ЛЮБОГО потока (Modbus-регистры, меню, любой модуль),
 * применяется в Alert_Tick() (Measure Task). Экземпляр - Alert_vector.c,
 * объявлен здесь -> доступен всему коду через агрегатор main_vector.h.
 * Индикацию ведёт сам арбитр Alert (статус ALERT_SOUND_TEST), поэтому тест
 * не конфликтует с тревогами и переживает смену лидера по приоритету.
 * =========================================================================*/
typedef struct
{
  volatile uint8_t  req;        /* 1 = заявка на запуск (сбрасывает движок)  */
  volatile uint8_t  stop;       /* 1 = заявка на останов                     */
  volatile uint16_t index;      /* индекс клипа в образе sounds.bin          */
  volatile uint8_t  repeats;    /* повторов фазы (0 и 1 = один)              */
  volatile uint8_t  loop;       /* 1 = крутить до stop / кнопки              */
  volatile uint8_t  active;     /* статус взведён (только чтение)            */
  volatile uint8_t  source;     /* 0 = клип из flash, 1 = beep (образа нет)  */
  volatile uint16_t last_index; /* что играли в последний раз                */
  volatile uint32_t since_ms;   /* метка запуска (для отсечки завершения)    */
  volatile uint32_t cnt_start;  /* запусков                                  */
  volatile uint32_t cnt_done;   /* завершений                                */
  volatile uint16_t count;      /* звуков в образе (audio_count), только R    */
} sound_test_t;

extern volatile sound_test_t sound_test;

/* Заявка на тест. КОНТЕКСТ: любой поток (только volatile-поля).
   index >= audio_count() -> 0; образа нет -> аварийный писк (source = 1).
   Повторный вызов во время теста перезапускает его с новым индексом.       */
void    SoundTest_Start(uint16_t index, uint8_t repeats, uint8_t loop);
void    SoundTest_Stop(void);
uint8_t SoundTest_Active(void);

#ifdef __cplusplus
}
#endif

#endif /* ALERT_VECTOR_H */
