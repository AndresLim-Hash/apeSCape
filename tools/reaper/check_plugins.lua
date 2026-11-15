-- Carga apeSCape (CLAP y VST3) y el referente en una pista de Reaper y anota lo que ve el DAW.
-- Uso: reaper.exe -nosplash -new -ignoreerrors <este archivo>
-- Resultado: research/measurements/reaper_check.txt

local here = debug.getinfo(1, "S").source:match("@?(.*[\\/])")
local out = io.open(here .. "..\\..\\research\\measurements\\reaper_check.txt", "w")
local function log(text) out:write(text .. "\n") end

log("REAPER " .. reaper.GetAppVersion())
reaper.InsertTrackAtIndex(0, false)
local track = reaper.GetTrack(0, 0)
reaper.SetMediaTrackInfo_Value(track, "I_NCHAN", 4)   -- canales 3/4 = sidechain

local function config(fx, key)
  local ok, value = reaper.TrackFX_GetNamedConfigParm(track, fx, key)
  return ok and value or "?"
end

local loaded = {}
for _, name in ipairs({ "CLAP: apeSCape", "VST3: apeSCape", "VST3: MULTISTAGE SIDECHAIN TRIAL" }) do
  local fx = reaper.TrackFX_AddByName(track, name, false, -1)
  if fx < 0 then
    log("NO CARGA | " .. name)
  else
    local _, shown = reaper.TrackFX_GetFXName(track, fx, "")
    local count = reaper.TrackFX_GetNumParams(track, fx)
    local _, inPins, outPins = reaper.TrackFX_GetIOSize(track, fx)
    log(string.format("CARGA | %s | nombre=%s | tipo=%s | params=%d | pines in=%d out=%d | pdc=%s",
      name, shown, config(fx, "fx_type"), count, inPins, outPins, config(fx, "pdc")))
    for p = 0, math.min(count, 20) - 1 do
      local _, pname = reaper.TrackFX_GetParamName(track, fx, p, "")
      local _, text = reaper.TrackFX_GetFormattedParamValue(track, fx, p, "")
      log(string.format("    %2d %s = %s", p, pname, text))
    end
    -- Un modo con latencia: la anticipación del prototipo en apeSCape, el modo Audio (8 ms) en el referente.
    reaper.TrackFX_SetParamNormalized(track, fx, name:find("apeSCape") and 16 or 0, 1.0)
    loaded[#loaded + 1] = { fx = fx, name = name }
  end
end

-- La latencia se declara desde el hilo de audio: se lee dos segundos después, con el motor en marcha.
local start = reaper.time_precise()
local function finish()
  if reaper.time_precise() - start < 2.0 then
    reaper.defer(finish)
    return
  end
  local _, device = reaper.GetAudioDeviceInfo("MODE", "")
  local _, rate = reaper.GetAudioDeviceInfo("SRATE", "")
  log("AUDIO | dispositivo=" .. device .. " | frecuencia=" .. rate)
  for _, item in ipairs(loaded) do
    log("PDC con latencia activada | " .. item.name .. " | " .. config(item.fx, "pdc") .. " muestras")
  end
  log("FIN")
  out:close()
end
reaper.defer(finish)
