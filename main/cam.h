// cam.h: OV9281 (MIPI-CSI) 取り込み。cam_check と同じ。 ※実機未確認
#pragma once
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include "linux/videodev2.h"
#include "esp_video_init.h"
#include "esp_video_device.h"
#include "esp_video_ioctl.h"
#include "esp_cam_sensor_types.h"
#include "esp_ldo_regulator.h"
#include "bin2.h"

#define CAM_NBUF 3
static int cam_fd = -1;
static uint32_t cam_w, cam_h, cam_bpl;    // cam_w/cam_h: 以降の処理に渡す画像の大きさ (ビニング後)
static uint32_t cam_nw, cam_nh;           // センサから届くフレームの大きさ (ビニング前)
static void *cam_buf[CAM_NBUF];
static uint8_t *cam_img8;                 // cam_w*cam_h (PSRAM)
static double cam_exp_min_s = 1e-5, cam_exp_max_s = 0.5;   // 露出の範囲 [s] (cam_start で決まる)
static double cam_tline_us = 9.1;                         // 1 行の時間 [us] (640x400: 9.1, 1280x720: 10.989)
static uint32_t cam_vts_base = 1096, cam_vts_cur;         // 既定 / 現在のフレーム長 [行]

static int cam_set_ctrl(uint32_t id, int32_t val) {
    struct v4l2_ext_control c = { .id = id, .value = val };
    struct v4l2_ext_controls cs = { .ctrl_class = V4L2_CTRL_ID2CLASS(id), .count = 1, .controls = &c };
    return ioctl(cam_fd, VIDIOC_S_EXT_CTRLS, &cs);
}
// センサのレジスタを V4L2 経由で直接読み書き (esp_cam_sensor の ioctl)。
// ドライバの露出 ctrl は上限が フレーム長-6行 (約10ms) で固定なので、VTS と露出を自分で書く。
static int cam_reg(int write, uint32_t reg, uint32_t *val) {
    esp_cam_sensor_reg_val_t r = { .regaddr = reg, .value = write ? *val : 0 };
    struct v4l2_ext_control c = { .id = write ? ESP_CAM_SENSOR_IOC_S_REG : ESP_CAM_SENSOR_IOC_G_REG, .size = sizeof r };
    c.p_u8 = (uint8_t *)&r;
    struct v4l2_ext_controls cs = { .ctrl_class = V4L2_CTRL_CLASS_ESP_CAM_IOCTL, .count = 1, .controls = &c };
    int ret = ioctl(cam_fd, write ? VIDIOC_S_EXT_CTRLS : VIDIOC_G_EXT_CTRLS, &cs);
    if (!ret && !write) *val = r.value;
    return ret;
}
// 露出 [s] を設定 (必要ならフレーム長を伸ばす)。範囲に丸めて、実際の露出 [s] を返す。
static double cam_set_exposure_s(double s) {
    if (s < cam_exp_min_s) s = cam_exp_min_s;
    if (s > cam_exp_max_s) s = cam_exp_max_s;
    uint32_t rows = (uint32_t)(s * 1e6 / cam_tline_us + 0.5);
    if (rows < 1) rows = 1;
    uint32_t vts = rows + 25;                         // データシート: 露出 <= VTS-25 行 (余裕をみる)
    if (vts < cam_vts_base) vts = cam_vts_base;
    if (vts > 65535) { vts = 65535; rows = vts - 25; }
    if (!cam_vts_cur) cam_vts_cur = cam_vts_base;
    uint32_t e16 = rows << 4, v;                      // 下位4bitは小数部
#define CAM_W8(reg, x) do { v = (x); cam_reg(1, (reg), &v); } while (0)
    if (vts > cam_vts_cur) { CAM_W8(0x380e, vts >> 8); CAM_W8(0x380f, vts & 0xff); }   // 伸ばす時は先に VTS
    CAM_W8(0x3500, (e16 >> 16) & 0x0f); CAM_W8(0x3501, (e16 >> 8) & 0xff); CAM_W8(0x3502, e16 & 0xff);
    if (vts < cam_vts_cur) { CAM_W8(0x380e, vts >> 8); CAM_W8(0x380f, vts & 0xff); }   // 縮める時は後で VTS
#undef CAM_W8
    cam_vts_cur = vts;
    return rows * cam_tline_us * 1e-6;
}

static void cam_to8(const uint8_t *src) {
#if CONFIG_EF_BIN2
    bin2x2(src, cam_bpl, cam_img8, cam_w, cam_h, CONFIG_EF_BIN2);   // 1280x720 → 640x360 (cam_start で RAW8・8bit 行を確認済み)
    return;
#endif
    if (cam_bpl == cam_w) { memcpy(cam_img8, src, (size_t)cam_w * cam_h); return; }
    for (uint32_t y = 0; y < cam_h; y++) {
        const uint8_t *r = src + (size_t)y * cam_bpl; uint8_t *d = cam_img8 + (size_t)y * cam_w;
        if (cam_bpl >= cam_w * 2) { for (uint32_t x = 0; x < cam_w; x++) d[x] = (uint8_t)((r[2*x] | (r[2*x+1] << 8)) >> 2); }
        else if (cam_bpl >= cam_w * 5 / 4) { for (uint32_t x = 0; x < cam_w; x += 4) { const uint8_t *g = r + (x/4)*5; d[x]=g[0]; d[x+1]=g[1]; d[x+2]=g[2]; d[x+3]=g[3]; } }
        else memcpy(d, r, cam_w);
    }
}

// skip 枚捨てて、次の 1 枚を cam_img8 に入れる。
static int cam_grab(int skip) {
    struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
    for (int i = 0; i <= skip; i++) {
        if (ioctl(cam_fd, VIDIOC_DQBUF, &b)) return -1;
        if (i == skip) cam_to8(cam_buf[b.index]);
        if (ioctl(cam_fd, VIDIOC_QBUF, &b)) return -1;
    }
    return 0;
}

static int cam_start(void) {
    // この基板は MIPI D-PHY の電源 (VDD_MIPI_DPHY) を内蔵 LDO の ch3 に繋いでいる → 2.5V を出す (回路図で確認)
    static esp_ldo_channel_handle_t ldo3;
    esp_ldo_channel_config_t lc = { .chan_id = 3, .voltage_mv = 2500 };
    esp_err_t le = esp_ldo_acquire_channel(&lc, &ldo3);
    if (le != ESP_OK) ESP_LOGW("cam", "LDO ch3 acquire: %s (他で取得済みなら無視してよい)", esp_err_to_name(le));
    esp_video_init_csi_config_t csi = {
        .sccb_config = { .init_sccb = true,
            .i2c_config = { .port = CONFIG_EF_SCCB_PORT, .scl_pin = CONFIG_EF_SCCB_SCL, .sda_pin = CONFIG_EF_SCCB_SDA },
            .freq = 100000 },
        .reset_pin = -1, .pwdn_pin = -1 };
    esp_video_init_config_t cfg = { .csi = &csi };
    if (esp_video_init(&cfg) != ESP_OK) return -1;
    cam_fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDWR);
    if (cam_fd < 0) return -2;
    // 取得形式は RAW8 を明示する (既定は ISP 変換後の RGB565 で 8bit 前提の処理に使えない)。大きいサイズから試す
#if CONFIG_EF_BIN2
    static const uint32_t sizes[][2] = { {1280, 720} };                   // ビニング: 1280x720 だけ (sdkconfig で CONFIG_CAMERA_OV9281_MIPI_RAW8_1280X720_50FPS=y が要る)
#else
    static const uint32_t sizes[][2] = { {640, 400}, {1280, 800}, {1280, 720} };   // 通常: センサの 640x400 モードを優先 (1280 モードを有効にしていても、 これまでと同じ動作)
#endif
    struct v4l2_format fmt; int fmt_ok = 0;
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        memset(&fmt, 0, sizeof fmt);
        fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        fmt.fmt.pix.width = sizes[i][0]; fmt.fmt.pix.height = sizes[i][1];
        fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_SBGGR8; fmt.fmt.pix.field = V4L2_FIELD_NONE;
        if (ioctl(cam_fd, VIDIOC_S_FMT, &fmt) == 0) { fmt_ok = 1; break; }
    }
    if (!fmt_ok) return -4;
    ioctl(cam_fd, VIDIOC_G_FMT, &fmt);
    if (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_SBGGR8) return -5;
    cam_nw = fmt.fmt.pix.width; cam_nh = fmt.fmt.pix.height;
    cam_bpl = fmt.fmt.pix.bytesperline ? fmt.fmt.pix.bytesperline : cam_nw;
#if CONFIG_EF_BIN2
    if (cam_bpl >= cam_nw * 5 / 4) return -7;                             // 8bit 以外の行 (RAW10 のパック等) は未対応
    cam_w = cam_nw / 2; cam_h = cam_nh / 2;
#else
    cam_w = cam_nw; cam_h = cam_nh;
#endif
    // モード別のセンサ定数 (esp_cam_sensor の ov9281 isp_info)
    if (cam_nw == 640) { cam_tline_us = 9.1;    cam_vts_base = 1096; }
    else              { cam_tline_us = 10.989; cam_vts_base = 1820; }
    cam_exp_min_s = cam_tline_us * 1e-6;                         // 1 行
    cam_exp_max_s = (65535 - 25) * cam_tline_us * 1e-6;          // VTS 最大 (640x400 で約 0.6 秒)
    cam_set_ctrl(V4L2_CID_GAIN, CONFIG_EF_GAIN);
    cam_img8 = heap_caps_malloc((size_t)cam_w * cam_h, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cam_img8) return -3;
    struct v4l2_requestbuffers rb = { .count = CAM_NBUF, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
    ioctl(cam_fd, VIDIOC_REQBUFS, &rb);
    for (int i = 0; i < CAM_NBUF; i++) {
        struct v4l2_buffer b = { .index = i, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
        ioctl(cam_fd, VIDIOC_QUERYBUF, &b);
        cam_buf[i] = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, cam_fd, b.m.offset);
        ioctl(cam_fd, VIDIOC_QBUF, &b);
    }
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    return ioctl(cam_fd, VIDIOC_STREAMON, &type);
}
