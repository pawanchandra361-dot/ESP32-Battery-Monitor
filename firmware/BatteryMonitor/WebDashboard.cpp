#include "WebDashboard.h"
#include "config.h"
#include <WiFi.h>
#include <WebServer.h>

static WebServer server(80);
static const BatteryStatus *gStatus = nullptr;

static const char INDEX_HTML[] PROGMEM = R"HTML(<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Battery Monitor</title>
<style>
:root{--bg:#0f1419;--card:#1a2129;--fg:#e6edf3;--mut:#8b98a5;--ok:#3fb950;--warn:#d29922;--bad:#f85149;--acc:#58a6ff}
*{box-sizing:border-box}body{margin:0;font-family:system-ui,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--fg)}
header{padding:16px;display:flex;justify-content:space-between;align-items:center;border-bottom:1px solid #263039}
h1{font-size:18px;margin:0}#st{font-weight:600;padding:4px 10px;border-radius:12px;background:#263039}
main{padding:16px;display:grid;gap:12px;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));max-width:960px;margin:auto}
.c{background:var(--card);border-radius:10px;padding:14px}.l{color:var(--mut);font-size:12px;text-transform:uppercase;letter-spacing:.05em}
.v{font-size:26px;font-weight:700;margin-top:6px}.s{color:var(--mut);font-size:13px;margin-top:4px}
.big{grid-column:1/-1;display:flex;gap:24px;align-items:center}
.bar{flex:1;height:34px;background:#263039;border-radius:8px;overflow:hidden}#fill{height:100%;width:0;transition:width .6s,background .6s}
#socv{font-size:48px;font-weight:800;min-width:130px}
#al{grid-column:1/-1}.ok{color:var(--ok)}.warn{color:var(--warn)}.bad{color:var(--bad)}
code{color:var(--mut);font-size:12px}
</style></head><body>
<header><h1>&#128267; Battery Monitor</h1><span id="st">...</span></header>
<main>
<div class="c big"><div id="socv">--%</div><div class="bar"><div id="fill"></div></div></div>
<div class="c"><div class="l">State of Health</div><div class="v" id="soh">--</div><div class="s" id="sohs"></div></div>
<div class="c"><div class="l">Voltage</div><div class="v" id="v">--</div><div class="s">per cell</div></div>
<div class="c"><div class="l">Current</div><div class="v" id="i">--</div><div class="s" id="pw"></div></div>
<div class="c"><div class="l">Temperature</div><div class="v" id="t">--</div><div class="s" id="ti"></div></div>
<div class="c"><div class="l">Capacity</div><div class="v" id="cap">--</div><div class="s" id="capd"></div></div>
<div class="c"><div class="l">Energy left</div><div class="v" id="e">--</div><div class="s" id="tt"></div></div>
<div class="c"><div class="l">Cycles (est.)</div><div class="v" id="cy">--</div><div class="s" id="dis"></div></div>
<div class="c"><div class="l">Gauge flags</div><div class="v" style="font-size:15px" id="fl">--</div><div class="s" id="cs"></div></div>
<div class="c" id="al"><div class="l">Alerts</div><div class="v" style="font-size:18px" id="alt">--</div><code id="up"></code></div>
</main>
<script>
const $=id=>document.getElementById(id);
function hm(m){if(m<0)return'--';return Math.floor(m/60)+'h '+String(m%60).padStart(2,'0')+'m'}
async function tick(){
 try{
  const d=await (await fetch('/api')).json();
  $('st').textContent=d.online?d.state:'GAUGE OFFLINE';
  $('socv').textContent=d.soc+'%';
  const f=$('fill');f.style.width=d.soc+'%';
  f.style.background=d.soc<=5?'var(--bad)':d.soc<=20?'var(--warn)':'var(--ok)';
  $('soh').textContent=d.soh+'%';$('soh').className='v '+(d.soh<80?'bad':'ok');
  $('sohs').textContent=d.soh_status+' | calc '+d.soh_calc.toFixed(1)+'%';
  $('v').textContent=(d.voltage_mv/1000).toFixed(3)+' V';
  $('i').textContent=(d.current_ma>0?'+':'')+d.current_ma+' mA';
  $('pw').textContent=d.power_mw+' mW | max load '+d.max_load_current_ma+' mA';
  $('t').textContent=d.temp_c.toFixed(1)+' °C';$('ti').textContent='gauge die '+d.internal_temp_c.toFixed(1)+' °C';
  $('cap').textContent=d.remaining_mah+' mAh';$('capd').textContent='full '+d.full_charge_mah+' / design '+d.design_mah+' mAh';
  $('e').textContent=d.energy_wh.toFixed(2)+' Wh';
  $('tt').textContent=d.state=='CHARGING'?'full in '+hm(d.ttf_min):'empty in '+hm(d.tte_min);
  $('cy').textContent=d.cycles.toFixed(2);$('dis').textContent=d.discharged_total_mah+' mAh discharged total';
  $('fl').textContent=d.flags_text;$('cs').textContent='flags '+d.flags+' | ctrl '+d.control_status;
  $('alt').textContent=d.alerts?d.alerts_text.replace(/,/g,'  •  '):'All OK';
  $('alt').className='v '+(d.alerts?'bad':'ok');
  $('up').textContent='uptime '+d.uptime_s+' s | samples '+d.samples;
 }catch(e){$('st').textContent='disconnected'}
}
tick();setInterval(tick,1000);
</script></body></html>)HTML";

static void handleRoot() { server.send_P(200, "text/html", INDEX_HTML); }

static void handleApi() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", gStatus ? statusToJson(*gStatus) : String("{}"));
}

void WebDashboard::begin(const BatteryStatus *status) {
#if WIFI_ENABLE
  status_ = status;
  gStatus = status;
  bool sta = false;

  if (strlen(WIFI_STA_SSID) > 0) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_STA_SSID, WIFI_STA_PASS);
    Serial.printf("[WiFi] connecting to \"%s\"", WIFI_STA_SSID);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < WIFI_CONNECT_TIMEOUT_MS) {
      delay(300);
      Serial.print('.');
    }
    Serial.println();
    sta = WiFi.status() == WL_CONNECTED;
    if (sta) info_ = "IP " + WiFi.localIP().toString();
    else Serial.println(F("[WiFi] STA failed, starting AP"));
  }
  if (!sta) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(WIFI_AP_SSID, WIFI_AP_PASS);
    info_ = "AP " + WiFi.softAPIP().toString();
  }

  server.on("/", handleRoot);
  server.on("/api", handleApi);
  server.onNotFound([]() { server.send(404, "text/plain", "not found"); });
  server.begin();
  started_ = true;
  Serial.printf("[WiFi] dashboard: http://%s/\n",
                sta ? WiFi.localIP().toString().c_str() : WiFi.softAPIP().toString().c_str());
#else
  (void)status;
#endif
}

void WebDashboard::loop() {
  if (started_) server.handleClient();
}
