// ЫвакОС - чип Atheros семейства AR9300 глазами драйвера net/ath9k.cpp.
// Все вызовы идут из одного потока. Прерываниями чипа не пользуемся, кольца опрашиваются.
#ifndef YVAK_ATH_H
#define YVAK_ATH_H
#ifdef __cplusplus
extern "C" {
#endif

// Память для чипа: адреса обязаны быть ниже 4 ГБ. phys2virt задаётся смещением.
struct yvak_ath_memory {
    void *rx;            unsigned rx_phys;       // YVAK_ATH_RX_BYTES
    void *tx;            unsigned tx_phys;       // YVAK_ATH_TX_BYTES
    void *status;        unsigned status_phys;   // YVAK_ATH_STATUS_BYTES
};
enum {
    YVAK_ATH_BUF = 4096,
    YVAK_ATH_RX_LP = 128, YVAK_ATH_RX_HP = 16,
    YVAK_ATH_TX_SLOTS = 8,                       // столько кадров помещается в очередь чипа
    YVAK_ATH_TXS = 512,
    YVAK_ATH_RX_BYTES = YVAK_ATH_BUF * (YVAK_ATH_RX_LP + YVAK_ATH_RX_HP),
    YVAK_ATH_TX_BYTES = YVAK_ATH_BUF * YVAK_ATH_TX_SLOTS,
    YVAK_ATH_STATUS_BYTES = 5 * 4096,
};
struct yvak_ath_stats { unsigned rx, rx_bad, tx, tx_failed, tx_retries, resets, reset_failed, rate_kbps, queued; int noise; };

int yvak_ath_open(volatile void *mmio, unsigned mmio_size, unsigned short device, const struct yvak_ath_memory *mem);
void yvak_ath_close(void);
const char *yvak_ath_error(void);
void yvak_ath_mac(unsigned char mac[6]);
unsigned yvak_ath_version(void);                 // старшие биты - версия, младшие - ревизия
int yvak_ath_has_5ghz(void);
int yvak_ath_rf_blocked(void);                   // 1: радио выключено кнопкой на корпусе

// Полный сброс и переход на частоту. scanning: слышать маяки всех сетей.
int yvak_ath_channel(int mhz, int scanning);
void yvak_ath_associate(const unsigned char bssid[6], unsigned aid);
void yvak_ath_sleep(void);

typedef void (*yvak_ath_frame)(const unsigned char *frame, int length, int dbm);
int yvak_ath_receive(yvak_ath_frame handler, int limit);   // сколько кадров разобрано
int yvak_ath_send(const unsigned char *frame, int length, int is_data);   // 0: очередь полна
void yvak_ath_reap(void);                        // забрать итоги передачи
void yvak_ath_maintain(void);                    // подстройка под шум, звать раз в 100 мс
void yvak_ath_get_stats(struct yvak_ath_stats *out);

#ifdef __cplusplus
}
#endif
#endif
