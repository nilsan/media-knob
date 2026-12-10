"""Build dependencies of Media Knob's album-art task (media_knob_art.h).

The task itself is plain C++ included by the project; this component only
pulls in what it links against: ESP-IDF's esp_http_client (+ TLS and the
certificate bundle for https art URLs), the JPEGDEC library (the same
version ESPHome's runtime_image uses) and LVGL's lv_image widget.
Config: a bare `media_knob_art:`.
"""

import esphome.codegen as cg
from esphome.components import esp32
import esphome.config_validation as cv

CODEOWNERS = []
DEPENDENCIES = ["esp32", "psram", "lvgl"]



def _use_lv_image(config):
    # The art lv_image is created at runtime (no YAML image widget with a
    # static src), so ask LVGL's codegen for lv_image support explicitly.
    from esphome.components.lvgl.defines import add_lv_use

    add_lv_use("image")
    return config


CONFIG_SCHEMA = cv.All(cv.Schema({}), _use_lv_image)


async def to_code(config):
    esp32.request_http_client()
    esp32.require_certificate_bundle()
    cg.add_library("JPEGDEC", "1.8.4", "https://github.com/bitbank2/JPEGDEC#1.8.4")
    # JPEGDEC's SIMD paths look for esp-dsp headers (see runtime_image).
    esp32.add_idf_component(name="espressif/esp-dsp", ref="1.8.2")
