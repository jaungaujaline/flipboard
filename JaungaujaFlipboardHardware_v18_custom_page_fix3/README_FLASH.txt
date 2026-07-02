Jaungauja Flipboard Hardware v18 Custom Page
===========================================

Baseline: v17 approved working firmware.

Added in v18:
- Admin custom page tab on /admin
- Six editable text rows, 12 display symbols each
- Persistent custom page enable checkbox
- Saved to SPIFFS as /custom_page.txt and retained after restart
- When enabled, the board stops normal timetable/intermission cycling and shows only the custom six-row page
- When disabled, normal Jaungauja timetable cycling resumes

Still included from v17:
- fixed page state machine
- baked timetable JSON fiction
- live centred JAUNGAUJA intermission page
- Wi-Fi/NTP and static IP 192.168.0.230
- mobile admin UI
- sound enable checkbox
- sound volume slider
- screen brightness slider
- flip delay 20-120 ms
- board hold 1000-15000 ms

Before flashing:
1. Edit WIFI_SSID and WIFI_PASSWORD in the .ino file.
2. Use Arduino ESP32 core 3.3.2.
3. Board: ESP32S3 Dev Module.
4. Flash Size: 16MB.
5. PSRAM: OPI PSRAM.
6. USB CDC On Boot: Enabled.
7. Upload Speed: 115200.

After boot:
- Admin page: http://192.168.0.230/admin
- Custom page controls are in the Custom page tab/section.

