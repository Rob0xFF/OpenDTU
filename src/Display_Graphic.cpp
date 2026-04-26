// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (C) 2023-2026 Thomas Basler and others
 */
#include "Display_Graphic.h"
#include "Configuration.h"
#include "Datastore.h"
#include "I18n.h"
#include "PinMapping.h"
#include <NetworkSettings.h>
#include <map>
#include <time.h>

std::map<DisplayType_t, std::function<U8G2*(uint8_t, uint8_t, uint8_t, uint8_t)>> display_types = {
    { DisplayType_t::PCD8544, [](uint8_t reset, uint8_t clock, uint8_t data, uint8_t cs) { return new U8G2_PCD8544_84X48_F_4W_HW_SPI(U8G2_R0, cs, data, reset); } },
    { DisplayType_t::SSD1306, [](uint8_t reset, uint8_t clock, uint8_t data, uint8_t cs) { return new U8G2_SSD1306_128X64_NONAME_F_HW_I2C(U8G2_R0, reset, clock, data); } },
    { DisplayType_t::SH1106, [](uint8_t reset, uint8_t clock, uint8_t data, uint8_t cs) { return new U8G2_SH1106_128X64_NONAME_F_HW_I2C(U8G2_R0, reset, clock, data); } },
    { DisplayType_t::SSD1309, [](uint8_t reset, uint8_t clock, uint8_t data, uint8_t cs) { return new U8G2_SSD1309_128X64_NONAME0_F_HW_I2C(U8G2_R0, reset, clock, data); } },
    { DisplayType_t::ST7567_GM12864I_59N, [](uint8_t reset, uint8_t clock, uint8_t data, uint8_t cs) { return new U8G2_ST7567_ENH_DG128064I_F_HW_I2C(U8G2_R0, reset, clock, data); } },
};

// Language defintion, respect order in translation lists
#define I18N_LOCALE_EN 0
#define I18N_LOCALE_DE 1
#define I18N_LOCALE_FR 2

static const char* const i18n_offline[] = { "Offline", "OFFLINE", "Offline" };
static const char* const i18n_current_power_w[] = { "☀ %.1f W ☀", "☀ %.1f W ☀", "%.1f W ☀" };
static const char* const i18n_current_power_kw[] = { "☀ %.1f kW ☀", "☀ %.1f kW ☀", "☀ %.1f kW ☀" };
static const char* const i18n_yield_today_wh[] = { "today: %.0f Wh", "Heute: %.0f Wh", "auj.: %.0f Wh" };
static const char* const i18n_yield_today_kwh[] = { "today: %.1f kWh", "Heute: %.1f kWh", "auj.: %.1f kWh" };
static const char* const i18n_yield_total_kwh[] = { "total: %.3f kWh", "Σ %.3f kWh", "total: %.3f kWh" };
static const char* const i18n_yield_total_mwh[] = { "total: %.0f kWh", "Σ %.0f kWh", "total: %.0f kWh" };
static const char* const i18n_date_format[] = { "%m/%d/%Y %H:%M", "%d.%m.%Y %H:%M", "%d/%m/%Y %H:%M" };

DisplayGraphicClass::DisplayGraphicClass()
    : _loopTask(TASK_IMMEDIATE, TASK_FOREVER, std::bind(&DisplayGraphicClass::loop, this))
{
}

DisplayGraphicClass::~DisplayGraphicClass()
{
    delete _display;
}

void DisplayGraphicClass::init(Scheduler& scheduler)
{
    const PinMapping_t& pin = PinMapping.get();
    _display_type = static_cast<DisplayType_t>(pin.display_type);
    if (!isValidDisplay()) {
        return;
    }

    auto constructor = display_types[_display_type];
    _display = constructor(
        pin.display_reset == GPIO_NUM_NC ? 255U : static_cast<uint8_t>(pin.display_reset),
        pin.display_clk == GPIO_NUM_NC ? 255U : static_cast<uint8_t>(pin.display_clk),
        pin.display_data == GPIO_NUM_NC ? 255U : static_cast<uint8_t>(pin.display_data),
        pin.display_cs == GPIO_NUM_NC ? 255U : static_cast<uint8_t>(pin.display_cs));

    if (_display_type == DisplayType_t::ST7567_GM12864I_59N) {
        _display->setI2CAddress(0x3F << 1);
    }

    _display->begin();
    _display->enableUTF8Print();
    setStatus(true);
    _diagram.init(scheduler, _display);

    scheduler.addTask(_loopTask);
    _loopTask.setInterval(_period);
    _loopTask.enable();

    auto& config = Configuration.get();
    setDiagramMode(static_cast<DiagramMode_t>(config.Display.Diagram.Mode));
    setOrientation(config.Display.Rotation);
    enablePowerSafe = config.Display.PowerSafe;
    enableScreensaver = config.Display.ScreenSaver;
    setContrast(config.Display.Contrast);
    setLocale(config.Display.Locale);
    setStartupDisplay();
}

void DisplayGraphicClass::calcLineHeights()
{
    setFont(0);
    uint8_t yOff = _display->getAscent() + _display->getAscent() / 2;

    _lineOffsets[0] = yOff;
    _lineOffsets[1] = yOff + 16;
    _lineOffsets[2] = yOff + 32;
    _lineOffsets[3] = yOff + 48;
}

void DisplayGraphicClass::setFont(const uint8_t line)
{
    switch (line) {
    case 0:
        _display->setFont(u8g2_font_fub20_tr);
        break;
    case 1:
        _display->setFont(u8g2_font_unifont_t_0_76);
        break;
    case 2:
        _display->setFont(u8g2_font_unifont_t_greek);
        break;
    default:
        _display->setFont(u8g2_font_unifont_t_0_76);
        break;
    }
}

bool DisplayGraphicClass::isValidDisplay()
{
    return _display_type > DisplayType_t::None && _display_type < DisplayType_Max;
}

void DisplayGraphicClass::printText(const char* text, const uint8_t line)
{
    setFont(line);

    uint8_t dispX = (_display->getDisplayWidth() - _display->getStrWidth(text)) / 2;

    if (dispX > _display->getDisplayWidth()) {
        dispX = 0;
    }

    _display->drawUTF8(dispX, _lineOffsets[line], text);
}

void DisplayGraphicClass::setOrientation(const uint8_t rotation)
{
    if (!isValidDisplay()) {
        return;
    }

    switch (rotation) {
    case 0:
        _display->setDisplayRotation(U8G2_R0);
        break;
    case 1:
        _display->setDisplayRotation(U8G2_R1);
        break;
    case 2:
        _display->setDisplayRotation(U8G2_R2);
        break;
    case 3:
        _display->setDisplayRotation(U8G2_R3);
        break;
    }

    _isLarge = (_display->getWidth() > 100);
    calcLineHeights();
}

void DisplayGraphicClass::setLocale(const String& locale)
{
    _display_language = locale;
    uint8_t idx = I18N_LOCALE_EN;
    if (locale == "de") {
        idx = I18N_LOCALE_DE;
    } else if (locale == "fr") {
        idx = I18N_LOCALE_FR;
    }

    _i18n_date_format = i18n_date_format[idx];
    _i18n_offline = i18n_offline[idx];
    _i18n_current_power_w = i18n_current_power_w[idx];
    _i18n_current_power_kw = i18n_current_power_kw[idx];
    _i18n_yield_today_wh = i18n_yield_today_wh[idx];
    _i18n_yield_today_kwh = i18n_yield_today_kwh[idx];
    _i18n_yield_total_kwh = i18n_yield_total_kwh[idx];
    _i18n_yield_total_mwh = i18n_yield_total_mwh[idx];

    I18n.readDisplayStrings(locale,
        _i18n_date_format,
        _i18n_offline,
        _i18n_current_power_w,
        _i18n_current_power_kw,
        _i18n_yield_today_wh,
        _i18n_yield_today_kwh,
        _i18n_yield_total_kwh,
        _i18n_yield_total_mwh);
}

void DisplayGraphicClass::setDiagramMode(DiagramMode_t mode)
{
    if (mode < DiagramMode_t::DisplayMode_Max) {
        _diagram_mode = mode;
    }
}

void DisplayGraphicClass::setStartupDisplay()
{
    if (!isValidDisplay()) {
        return;
    }

    _display->clearBuffer();
    printText("OpenDTU!", 0);
    _display->sendBuffer();
}

DisplayGraphicDiagramClass& DisplayGraphicClass::Diagram()
{
    return _diagram;
}

void DisplayGraphicClass::loop()
{
    _loopTask.setInterval(_period);

    _display->clearBuffer();
    bool displayPowerSave = false;
    bool showText = true;

    //=====> Actual Production ==========
    if (Datastore.getIsAtLeastOneReachable()) {
        displayPowerSave = false;
        if (_isLarge) {
            uint8_t screenSaverOffsetX = enableScreensaver ? (_mExtra % 7) : 0;
            switch (_diagram_mode) {
            case DiagramMode_t::Small:
                _diagram.redraw(screenSaverOffsetX, CHART_POSX, CHART_POSY, CHART_WIDTH, CHART_HEIGHT, false);
                break;
            case DiagramMode_t::Fullscreen:
                // Every 10 seconds
                if (_mExtra % (10 * 2) < 10) {
                    _diagram.redraw(screenSaverOffsetX, 0, 0, _display->getDisplayWidth(), _display->getDisplayHeight(), true);
                    showText = false;
                }
                break;
            default:
                break;
            }
        }
        if (showText) {
            const float watts = Datastore.getTotalAcPowerEnabled();
            if (watts > 999) {
                snprintf(_fmtText, sizeof(_fmtText), _i18n_current_power_kw.c_str(), watts / 1000);
            } else {
                snprintf(_fmtText, sizeof(_fmtText), _i18n_current_power_w.c_str(), watts);
            }
            printText(_fmtText, 0);
        }
        _previousMillis = millis();
    }
    //<=======================

    //=====> Offline ===========
    else {
        printText(_i18n_offline.c_str(), 0);
        // check if it's time to enter power saving mode
        if (millis() - _previousMillis >= (_interval * 2)) {
            displayPowerSave = enablePowerSafe;
        }
    }
    //<=======================

    if (showText) {
        // Daily production
        float wattsToday = Datastore.getTotalAcYieldDayEnabled();
        if (wattsToday >= 10000) {
            snprintf(_fmtText, sizeof(_fmtText), _i18n_yield_today_kwh.c_str(), wattsToday / 1000);
        } else {
            snprintf(_fmtText, sizeof(_fmtText), _i18n_yield_today_wh.c_str(), wattsToday);
        }
        printText(_fmtText, 1);

        // Total production
        const float wattsTotal = Datastore.getTotalAcYieldTotalEnabled();
        auto const format = (wattsTotal >= 1000) ? _i18n_yield_total_mwh : _i18n_yield_total_kwh;
        snprintf(_fmtText, sizeof(_fmtText), format.c_str(), wattsTotal);
        printText(_fmtText, 2);

        // Private display patch: no fourth line with IP/date/time.
    }

    _display->sendBuffer();

    _mExtra++;

    if (!_displayTurnedOn) {
        displayPowerSave = true;
    }

    _display->setPowerSave(displayPowerSave);
}

void DisplayGraphicClass::setContrast(const uint8_t contrast)
{
    if (!isValidDisplay()) {
        return;
    }
    _display->setContrast(contrast * 2.55f);
}

void DisplayGraphicClass::setStatus(const bool turnOn)
{
    _displayTurnedOn = turnOn;
}

DisplayGraphicClass Display;
