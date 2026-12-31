// Чем ath9k из Linux пользуется от своего ядра: ровно столько, сколько нужно файлам
// из third_party/ath9k. Сами функции лежат в yvak_ath_os.c и net/ath9k.cpp.
#ifndef YVAK_ATH9K_LINUX_H
#define YVAK_ATH9K_LINUX_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <string.h>

typedef uint8_t u8, __u8; typedef uint16_t u16, __u16; typedef uint32_t u32, __u32; typedef uint64_t u64, __u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef u16 __le16, __be16; typedef u32 __le32, __be32; typedef u64 __le64, __be64;
typedef u8 u_int8_t; typedef u16 u_int16_t; typedef u32 u_int32_t;
typedef u64 dma_addr_t; typedef unsigned gfp_t; typedef long yvak_off_t;
#ifndef YVAK_HAVE_OFF_T
#define off_t yvak_off_t
#endif

#define CONFIG_ATH9K_PCOEM 1
#define CONFIG_ATH9K_RFKILL 1
#define NR_CPUS 64
#define num_possible_cpus() NR_CPUS
enum { WLAN_RC_PHY_OFDM, WLAN_RC_PHY_CCK };
#define PAGE_SIZE 4096
#define ETH_ALEN 6
#define HZ 1000
#define GFP_KERNEL 0
#define GFP_ATOMIC 0
#define BITS_PER_LONG 64
#define BITS_PER_BYTE 8
#define USEC_PER_MSEC 1000L
#define USEC_PER_SEC 1000000L
#define NSEC_PER_USEC 1000L

#define EIO 5
#define ENOMEM 12
#define EINVAL 22
#define ENODEV 19
#define ENOSPC 28
#define EOPNOTSUPP 95
#define EINPROGRESS 115
#define ETIMEDOUT 110
#define ERANGE 34

#define __packed __attribute__((packed))
#define __aligned(x) __attribute__((aligned(x)))
#define __printf(a, b)
#define __maybe_unused __attribute__((unused))
#define __iomem
#define __force
#define fallthrough __attribute__((fallthrough))
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define READ_ONCE(x) (*(const volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, v) (*(volatile __typeof__(x) *)&(x) = (v))
#define EXPORT_SYMBOL(x)
#define EXPORT_SYMBOL_GPL(x)
#define MODULE_AUTHOR(x)
#define MODULE_DESCRIPTION(x)
#define MODULE_LICENSE(x)
#define KBUILD_MODNAME "ath9k"
#define struct_group(NAME, ...) union { struct { __VA_ARGS__ }; struct { __VA_ARGS__ } NAME; }

#define BIT(n) (1UL << (n))
#define GENMASK(h, l) (((~0UL) << (l)) & (~0UL >> (BITS_PER_LONG - 1 - (h))))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define roundup(x, y) ((((x) + ((y) - 1)) / (y)) * (y))
#define min(a, b) ({ __typeof__(a) a_ = (a); __typeof__(b) b_ = (b); a_ < b_ ? a_ : b_; })
#define max(a, b) ({ __typeof__(a) a_ = (a); __typeof__(b) b_ = (b); a_ > b_ ? a_ : b_; })
#define min_t(t, a, b) ({ t a_ = (a); t b_ = (b); a_ < b_ ? a_ : b_; })
#define max_t(t, a, b) ({ t a_ = (a); t b_ = (b); a_ > b_ ? a_ : b_; })
#define clamp(v, lo, hi) min(max(v, lo), hi)
#define clamp_t(t, v, lo, hi) min_t(t, max_t(t, v, lo), hi)
#define clamp_val(v, lo, hi) clamp_t(__typeof__(v), v, lo, hi)
#define swap(a, b) do { __typeof__(a) t_ = (a); (a) = (b); (b) = t_; } while (0)
#define abs(x) ({ __typeof__(x) x_ = (x); x_ < 0 ? -x_ : x_; })

#define cpu_to_le16(x) ((u16)(x))
#define cpu_to_le32(x) ((u32)(x))
#define le16_to_cpu(x) ((u16)(x))
#define le32_to_cpu(x) ((u32)(x))
#define swab16(x) __builtin_bswap16(x)
#define swab32(x) __builtin_bswap32(x)
#define cpu_to_be16(x) swab16(x)
#define cpu_to_be32(x) swab32(x)
#define be16_to_cpu(x) swab16(x)
#define be32_to_cpu(x) swab32(x)
static inline u16 get_unaligned_le16(const void *p) { const u8 *b = p; return (u16)(b[0] | b[1] << 8); }
static inline u32 get_unaligned_le32(const void *p) { const u8 *b = p; return b[0] | b[1] << 8 | b[2] << 16 | (u32)b[3] << 24; }
static inline u16 get_unaligned_be16(const void *p) { const u8 *b = p; return (u16)(b[0] << 8 | b[1]); }

#define BITS_TO_LONGS(n) DIV_ROUND_UP(n, BITS_PER_LONG)
#define DECLARE_BITMAP(name, bits) unsigned long name[BITS_TO_LONGS(bits)]
static inline void set_bit(int n, unsigned long *m) { m[n / 64] |= 1UL << (n % 64); }
static inline void clear_bit(int n, unsigned long *m) { m[n / 64] &= ~(1UL << (n % 64)); }
static inline bool test_bit(int n, const unsigned long *m) { return m[n / 64] >> (n % 64) & 1; }
#define for_each_set_bit(bit, map, size) for ((bit) = 0; (bit) < (size); ++(bit)) if (!test_bit(bit, map)) {} else
static inline s32 sign_extend32(u32 v, int top) { int s = 31 - top; return (s32)(v << s) >> s; }
#define hweight8(x) __builtin_popcount((u8)(x))
#define hweight32(x) __builtin_popcount((u32)(x))
#define fls(x) ((x) ? 32 - __builtin_clz(x) : 0)
#define ffs(x) __builtin_ffs(x)
#define ilog2(x) (31 - __builtin_clz(x))

typedef struct { int counter; } atomic_t;
#define atomic_set(a, v) __atomic_store_n(&(a)->counter, (v), __ATOMIC_SEQ_CST)
#define atomic_read(a) __atomic_load_n(&(a)->counter, __ATOMIC_SEQ_CST)
#define atomic_inc(a) ((void)__atomic_add_fetch(&(a)->counter, 1, __ATOMIC_SEQ_CST))
#define atomic_dec(a) ((void)__atomic_sub_fetch(&(a)->counter, 1, __ATOMIC_SEQ_CST))
#define atomic_inc_and_test(a) (__atomic_add_fetch(&(a)->counter, 1, __ATOMIC_SEQ_CST) == 0)
// Весь чип держит один поток, спинлоки ath9k не нужны.
typedef struct { int none; } spinlock_t;
#define spin_lock_init(l) ((void)(l))
#define lockdep_assert_held(l) ((void)(l))
struct timer_list { int none; };
struct list_head { struct list_head *next, *prev; };
struct work_struct { int none; };

void yvak_ath_udelay(unsigned us);
unsigned long yvak_ath_ms(void);
void yvak_ath_log(const char *fmt, ...);
void *yvak_ath_alloc(size_t n);
void yvak_ath_free(void *p);
#define udelay(us) yvak_ath_udelay(us)
#define mdelay(ms) yvak_ath_udelay((ms) * 1000u)
#define msleep(ms) yvak_ath_udelay((ms) * 1000u)
#define usleep_range(a, b) yvak_ath_udelay(a)
#define jiffies yvak_ath_ms()
#define msecs_to_jiffies(ms) ((unsigned long)(ms))
#define jiffies_to_msecs(j) ((unsigned)(j))
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define time_before(a, b) time_after(b, a)
#define time_after_eq(a, b) ((long)((a) - (b)) >= 0)
struct timespec64 { s64 tv_sec; long tv_nsec; };
static inline void ktime_get_raw_ts64(struct timespec64 *t) { unsigned long ms = yvak_ath_ms(); t->tv_sec = (s64)(ms / 1000); t->tv_nsec = (long)(ms % 1000) * 1000000L; }
static inline void *kzalloc(size_t n, gfp_t f) { (void)f; return yvak_ath_alloc(n); }
static inline void *kcalloc(size_t n, size_t s, gfp_t f) { (void)f; return yvak_ath_alloc(n * s); }
#define kmalloc_array(n, s, f) kcalloc(n, s, f)
#define kmalloc(n, f) kzalloc(n, f)
#define kfree(p) yvak_ath_free((void *)(p))

#define KERN_EMERG ""
#define KERN_ALERT ""
#define KERN_CRIT ""
#define KERN_ERR ""
#define KERN_WARNING ""
#define KERN_NOTICE ""
#define KERN_INFO ""
#define KERN_DEBUG ""
#define ath_printk(level, common, fmt, ...) yvak_ath_log(fmt, ##__VA_ARGS__)
#define dev_err(dev, fmt, ...) yvak_ath_log(fmt, ##__VA_ARGS__)
#define pr_err(fmt, ...) yvak_ath_log(fmt, ##__VA_ARGS__)
#define WARN_ON(c) ({ bool c_ = !!(c); if (unlikely(c_)) yvak_ath_log("предупреждение %s:%d\n", __FILE__, __LINE__); c_; })
#define WARN_ON_ONCE(c) WARN_ON(c)
#define WARN(c, ...) WARN_ON(c)
#define BUG_ON(c) WARN_ON(c)
#define scnprintf(buf, size, ...) 0

struct ath9k_platform_data { const char *eeprom_name; u16 eeprom_data[2048]; bool endian_check, is_clk_25mhz, tx_gain_buffalo, disable_2ghz, disable_5ghz, led_active_high, use_eeprom; int led_pin; u32 gpio_mask, gpio_val; u8 *macaddr; int (*get_mac_revision)(void); int (*external_reset)(void); };
struct device { void *platform_data; };
struct module; struct sk_buff;
struct firmware { size_t size; const u8 *data; };
#define request_irq(...) 0
#define gpio_is_valid(g) 0
#define gpio_free(g) ((void)(g))
#define gpio_get_value(g) 0
#define gpio_set_value(g, v) ((void)(g), (void)(v))
#define gpio_request_one(g, f, l) (-EINVAL)
#define devm_gpio_request_one(d, g, f, l) (-EINVAL)
#define GPIOF_IN 0
#define GPIOF_OUT_INIT_LOW 0

static inline bool is_multicast_ether_addr(const u8 *a) { return a[0] & 1; }
static inline bool is_zero_ether_addr(const u8 *a) { return !(a[0] | a[1] | a[2] | a[3] | a[4] | a[5]); }
static inline bool is_valid_ether_addr(const u8 *a) { return !is_multicast_ether_addr(a) && !is_zero_ether_addr(a); }
static inline void eth_random_addr(u8 *a) { unsigned long v = yvak_ath_ms() * 2654435761UL; for (int i = 0; i < 6; ++i) a[i] = (u8)(v >> (i * 8)); a[0] = (u8)((a[0] & 0xfe) | 2); }
#define eth_broadcast_addr(a) memset(a, 0xff, ETH_ALEN)
#define ether_addr_copy(d, s) memcpy(d, s, ETH_ALEN)

enum nl80211_band { NL80211_BAND_2GHZ, NL80211_BAND_5GHZ, NUM_NL80211_BANDS };
enum nl80211_iftype { NL80211_IFTYPE_UNSPECIFIED, NL80211_IFTYPE_ADHOC, NL80211_IFTYPE_STATION, NL80211_IFTYPE_AP,
                      NL80211_IFTYPE_AP_VLAN, NL80211_IFTYPE_WDS, NL80211_IFTYPE_MONITOR, NL80211_IFTYPE_MESH_POINT,
                      NL80211_IFTYPE_OCB };
enum nl80211_dfs_regions { NL80211_DFS_UNSET, NL80211_DFS_FCC, NL80211_DFS_ETSI, NL80211_DFS_JP };
enum rate_info_bw { RATE_INFO_BW_20, RATE_INFO_BW_5, RATE_INFO_BW_10, RATE_INFO_BW_40 };
#define RX_ENC_FLAG_SHORTPRE BIT(0)
#define RX_ENC_FLAG_SHORT_GI BIT(2)
#define RX_ENC_FLAG_STBC_SHIFT 4
struct ieee80211_channel { enum nl80211_band band; u32 center_freq; u16 hw_value; u32 flags; int max_antenna_gain; int max_power; int max_reg_power; };
struct ieee80211_supported_band { struct ieee80211_channel *channels; int n_channels; };
struct ieee80211_conf { struct { struct ieee80211_channel *chan; } chandef; int power_level; bool radar_enabled; };
struct ieee80211_hw { struct ieee80211_conf conf; void *priv; };
struct cfg80211_chan_def; struct ieee80211_hdr; struct ieee80211_rx_status; struct regulatory_request; struct wiphy;
struct ieee80211_vif { enum nl80211_iftype type; u8 addr[ETH_ALEN]; };
struct ieee80211_sta { u8 addr[ETH_ALEN]; };
struct ieee80211_key_conf { u32 cipher; u8 keyidx; u16 flags; u8 keylen; u8 key[32]; };
#define IEEE80211_KEY_FLAG_PAIRWISE BIT(3)
#define IEEE80211_WEP_NKID 4
#define NL80211_TKIP_DATA_OFFSET_TX_MIC_KEY 16
#define NL80211_TKIP_DATA_OFFSET_RX_MIC_KEY 24
#define WLAN_KEY_LEN_WEP40 5
#define WLAN_KEY_LEN_WEP104 13
#define WLAN_CIPHER_SUITE_WEP40 0x000FAC01
#define WLAN_CIPHER_SUITE_TKIP 0x000FAC02
#define WLAN_CIPHER_SUITE_CCMP 0x000FAC04
#define WLAN_CIPHER_SUITE_WEP104 0x000FAC05
#endif
