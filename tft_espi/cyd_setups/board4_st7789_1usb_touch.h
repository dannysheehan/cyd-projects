// CYD board #4: 1x micro-USB, XPT2046 touch, on Danny's Ubuntu box (MAC 44:1d:64:f3:e6:54).
// Panel ID unreadable (MISO not wired) -> ST7789 like board 3 (TPM408-2.8): RGB order, inversion set at runtime (default ON).
#define USER_SETUP_INFO "CYD4_ST7789"
#define ST7789_DRIVER
#define TFT_WIDTH  240
#define TFT_HEIGHT 320
#define TFT_RGB_ORDER TFT_RGB
#define TFT_BL   21
#define TFT_BACKLIGHT_ON HIGH
#define TFT_MISO 12
#define TFT_MOSI 13
#define TFT_SCLK 14
#define TFT_CS   15
#define TFT_DC    2
#define TFT_RST  -1
#define USE_HSPI_PORT
#define LOAD_GLCD
#define LOAD_FONT2
#define LOAD_FONT4
#define LOAD_FONT6
#define LOAD_FONT7
#define LOAD_FONT8
#define LOAD_GFXFF
#define SMOOTH_FONT
#define SPI_FREQUENCY  40000000
#define SPI_READ_FREQUENCY  16000000
