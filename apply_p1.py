"""
Перевод разбора пакета ГА на SNS_Dev_Type (без промежуточного str_ble_data_set_t).
Пакет компактный: только включённые каналы, выключенных в пакете нет.
"""
import shutil

BLE_C = "Core/VectorLib/Src/Ble_vector.c"
BAK   = BLE_C + ".bak_gas"

NEW_FUNC = '''/**
 * @brief  Payload DevType 4 (AVIS) -> сразу в SNS_Dev_Type (stg.Connected_device).
 * @param  p    payload (шапка 6 Б + компактные записи каналов); len - длина.
 * @retval Нет. Контекст: BLE-поток (ble_parse_devdata).
 *
 * [B2] Пакет КОМПАКТНЫЙ: в нём только записи ВКЛЮЧЁННЫХ каналов подряд,
 * выключенных каналов в пакете НЕТ. Разворот по маске: k-я запись пакета ->
 * Sensor[позиция k-го установленного бита в sensors_enabled].
 * Выключенные каналы -> channel = 0xFF.
 * Промежуточный слой (str_ble_data_set_t / rx_data_set) не используется.
 */
static void ble_apply_gas_payload(const uint8_t *p, uint16_t len)
{
\tSNS_Dev_Type *d = &ble_state.stg.Connected_device;
\tuint8_t ver, sens_en, n_ch, rec_size, wire_idx;
\tuint16_t off;
\tuint32_t agg = 0;
\tuint8_t i;

\tif (len < SIZE_STR_BLE_DATA_SET_HDR) { return; }

\t/* Шапка 6 Б: [0]=ver, [1]=dev_id, [2]=hw, [3]=fw, [4]=charge, [5]=sensors_enabled(биты 0..4) */
\tver     = p[0];
\tsens_en = (uint8_t)(p[5] & 0x1Fu);

\t/* Число включённых каналов = число записей в пакете */
\tn_ch = 0;
\tfor (i = 0; i < COUNT_CHAN_BLE; i++) {
\t\tif ((sens_en & (uint8_t)(1u << i)) != 0u) { n_ch++; }
\t}

\t/* Размер записи канала по версии пакета */
\tif (ver == BLE_DATA_STRUCT_VER) {
\t\trec_size = SIZE_BLE_SENSOR_REC_V3;\t/* 6 Б */
\t} else if (ver == 2u) {
\t\trec_size = SIZE_BLE_SENSOR_REC_V2;\t/* 5 Б, legacy */
\t} else {
\t\tLOG_W(VLOG_M_COM, "BLE: gas ver %u unknown", (unsigned)ver);
\t\treturn;
\t}
\tif (len < (uint16_t)(SIZE_STR_BLE_DATA_SET_HDR + rec_size * (uint16_t)n_ch)) {
\t\tLOG_W(VLOG_M_COM, "BLE: gas pkt short %u", (unsigned)len);
\t}

\t/* Заполняем шапку SNS_Dev_Type */
\td->dev_id                 = p[1];
\td->HardwareVersion        = p[2];
\td->FirmwareVersion        = p[3];
\td->battery_charge_percent = p[4];

\t/* [B2] Разворот компактных записей по маске:
\t   запись пакета с wire_idx -> Sensor[номер канала = позиция бита в маске] */
\toff = SIZE_STR_BLE_DATA_SET_HDR;
\twire_idx = 0u;
\tfor (i = 0; i < COUNT_CHAN_BLE; i++) {
\t\tif ((sens_en & (uint8_t)(1u << i)) != 0u) {
\t\t\t/* Канал включён -> берём очередную запись из пакета */
\t\t\tif ((uint16_t)(off + rec_size) > len) { break; }
\t\t\td->Sensor[i].channel          = i;
\t\t\td->Sensor[i].num_formula_gas  = p[off];
\t\t\td->Sensor[i].ConcentrationVal = (float)(uint16_t)(p[off + 1u] | ((uint16_t)p[off + 2u] << 8));
\t\t\td->Sensor[i].StateErr         = p[off + 3u];
\t\t\tif (ver == BLE_DATA_STRUCT_VER) {
\t\t\t\td->Sensor[i].Setting = (uint16_t)(p[off + 4u] | ((uint16_t)p[off + 5u] << 8));
\t\t\t} else {
\t\t\t\td->Sensor[i].Setting = p[off + 4u];\t/* ver2: Setting u8 */
\t\t\t}
\t\t\tagg |= d->Sensor[i].StateErr;
\t\t\toff = (uint16_t)(off + rec_size);
\t\t\twire_idx++;
\t\t} else {
\t\t\t/* [B2] Канал выключен (отсутствует в пакете) -> помечаем 0xFF */
\t\t\td->