#pragma once
#include <Arduino.h>
#include <pgmspace.h>

static const char BAKED_TIMETABLE_JSON[] PROGMEM = R"JAUN_JSON(
{
  "generated": "2026-06",
  "source": "Baked ViVi Skulte-line theatre timetable for Jaungauja hardware",
  "station": "GAUJA",
  "notes": "Fictional GAUJA departures using route-valid downstream stops and believable service spacing. Not live data.",
  "entries": [
    {
      "time": "05:07",
      "destination": "CARNIKAVA",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "05:24",
      "destination": "LILASTE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "05:51",
      "destination": "VECĀĶI",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "06:18",
      "destination": "ĶĪŠUPE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "06:47",
      "destination": "ZEMITĀNI",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "07:12",
      "destination": "SAULKRASTI",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "07:39",
      "destination": "RĪGA",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "08:08",
      "destination": "PABAŽI",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "08:37",
      "destination": "MANGAĻI",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "09:16",
      "destination": "INČUPE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "09:49",
      "destination": "GARCIEMS",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "10:24",
      "destination": "SKULTE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "10:57",
      "destination": "BRASA",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "11:34",
      "destination": "LILASTE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "12:07",
      "destination": "ZIEMEĻBLĀZMA",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "12:42",
      "destination": "ĶĪŠUPE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "13:17",
      "destination": "DAUDERI",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "13:54",
      "destination": "SAULKRASTI",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "14:27",
      "destination": "KALNGALE",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "15:04",
      "destination": "PABAŽI",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "15:37",
      "destination": "RĪGA",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "16:12",
      "destination": "SKULTE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "16:39",
      "destination": "CARNIKAVA",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "17:08",
      "destination": "INČUPE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "17:37",
      "destination": "VECDAUGAVA",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "18:12",
      "destination": "LILASTE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "18:47",
      "destination": "ZEMITĀNI",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "19:22",
      "destination": "SAULKRASTI",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "19:57",
      "destination": "GARUPE",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "20:34",
      "destination": "ĶĪŠUPE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "21:07",
      "destination": "MANGAĻI",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "21:42",
      "destination": "PABAŽI",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "22:17",
      "destination": "RĪGA",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "22:56",
      "destination": "SKULTE",
      "platform": 2,
      "direction": "S"
    },
    {
      "time": "23:29",
      "destination": "BRASA",
      "platform": 1,
      "direction": "R"
    },
    {
      "time": "23:54",
      "destination": "LILASTE",
      "platform": 2,
      "direction": "S"
    }
  ]
}
)JAUN_JSON";
