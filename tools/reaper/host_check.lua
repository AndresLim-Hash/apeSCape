-- Fase 10: apeSCape (VST3 y CLAP) dentro de Reaper, con audio real y render.
-- Uso: reaper.exe -nosplash -new -ignoreerrors <este archivo>
-- Necesita build/reaper_test/bass.wav y kick.wav (los crea tools/reaper/make_test_audio.py).
-- Deja: build/reaper_test/*.wav (renders), ventana_abierta.txt (aviso para la captura) y
--       research/measurements/reaper_host_check.txt

local here = debug.getinfo(1, "S").source:match("@?(.*[\\/])")
local work = here .. "..\\..\\build\\reaper_test\\"
local out = io.open(here .. "..\\..\\research\\measurements\\reaper_host_check.txt", "w")
local function log(text) out:write(text .. "\n") out:flush() end

log("REAPER " .. reaper.GetAppVersion())

-- Pista 1: bajo, 4 canales (3/4 = sidechain). Pista 2: kick, solo hacia el sidechain de la 1.
reaper.InsertTrackAtIndex(0, false)
reaper.InsertTrackAtIndex(1, false)
local bassTrack, kickTrack = reaper.GetTrack(0, 0), reaper.GetTrack(0, 1)
reaper.SetMediaTrackInfo_Value(bassTrack, "I_NCHAN", 4)

local function place(track, file)
  reaper.SetOnlyTrackSelected(track)
  reaper.SetEditCurPos(0, false, false)
  reaper.InsertMedia(work .. file, 0)
end
place(bassTrack, "bass.wav")
place(kickTrack, "kick.wav")
reaper.SetMediaTrackInfo_Value(kickTrack, "B_MAINSEND", 0)
local send = reaper.CreateTrackSend(kickTrack, bassTrack)
reaper.SetTrackSendInfo_Value(kickTrack, 0, send, "I_DSTCHAN", 2)

local function config(track, fx, key)
  local ok, value = reaper.TrackFX_GetNamedConfigParm(track, fx, key)
  return ok and value or "?"
end

local function findParam(track, fx, name)
  for p = 0, reaper.TrackFX_GetNumParams(track, fx) - 1 do
    local _, pname = reaper.TrackFX_GetParamName(track, fx, p, "")
    if pname == name then return p end
  end
  log("FALLO | no existe el parametro " .. name)
  return -1
end

local function set(track, fx, name, value)
  local p = findParam(track, fx, name)
  if p >= 0 then reaper.TrackFX_SetParamNormalized(track, fx, p, value) end
end

local function render(name)
  reaper.GetSetProjectInfo_String(0, "RENDER_FILE", work, true)
  reaper.GetSetProjectInfo_String(0, "RENDER_PATTERN", name, true)
  reaper.GetSetProjectInfo_String(0, "RENDER_FORMAT", "ZXZhdxgAAA==", true)   -- WAV de 24 bits
  reaper.GetSetProjectInfo(0, "RENDER_SETTINGS", 0, true)                       -- mezcla maestra
  reaper.GetSetProjectInfo(0, "RENDER_BOUNDSFLAG", 0, true)                     -- tramo a medida
  reaper.GetSetProjectInfo(0, "RENDER_STARTPOS", 0.0, true)
  reaper.GetSetProjectInfo(0, "RENDER_ENDPOS", 6.0, true)
  reaper.GetSetProjectInfo(0, "RENDER_SRATE", 48000, true)
  reaper.GetSetProjectInfo(0, "RENDER_CHANNELS", 2, true)
  reaper.GetSetProjectInfo(0, "RENDER_TAILFLAG", 0, true)
  reaper.GetSetProjectInfo(0, "RENDER_DITHER", 0, true)
  os.remove(work .. name .. ".wav")
  reaper.Main_OnCommand(42230, 0)   -- renderizar con los ajustes actuales y cerrar el dialogo
  local f = io.open(work .. name .. ".wav", "rb")
  if f then f:close() log("RENDER | " .. name .. ".wav") else log("FALLO | no se ha creado " .. name .. ".wav") end
end

-- Maquina de pasos: cada uno espera `wait` segundos antes del siguiente (la latencia se declara desde un temporizador).
local formats = { "VST3: apeSCape", "CLAP: apeSCape" }
local steps = {}
local function step(wait, fn) steps[#steps + 1] = { wait = wait, fn = fn } end

for index, name in ipairs(formats) do
  local tag = name:sub(1, 4):gsub(":", ""):lower()
  local fx

  step(0.5, function()
    fx = reaper.TrackFX_AddByName(bassTrack, name, false, -1)
    if fx < 0 then log("FALLO | no carga " .. name) return end
    local _, inPins, outPins = reaper.TrackFX_GetIOSize(bassTrack, fx)
    log(string.format("CARGA | %s | tipo=%s | params=%d | pines in=%d out=%d | pdc=%s",
      name, config(bassTrack, fx, "fx_type"), reaper.TrackFX_GetNumParams(bassTrack, fx), inPins, outPins, config(bassTrack, fx, "pdc")))
    reaper.TrackFX_Show(bassTrack, fx, 3)      -- ventana flotante
  end)

  step(2.5, function()
    local hwnd = reaper.TrackFX_GetFloatingWindow(bassTrack, fx)
    log("VENTANA | " .. name .. " | " .. (hwnd and "abierta" or "FALLO: no se ha abierto"))
    local mark = io.open(work .. "ventana_abierta.txt", "w")
    mark:write(tag) mark:close()
  end)

  step(5.0, function()                          -- margen para la captura de pantalla
    os.remove(work .. "ventana_abierta.txt")
    -- Modo Audio + Adaptive: 5 ms + 100 ms de latencia.
    set(bassTrack, fx, "Disparo", 1.0)
    set(bassTrack, fx, "Interacción", 1.0 / 3.0)
  end)

  step(1.5, function()
    log("PDC Audio + Adaptive | " .. name .. " | " .. config(bassTrack, fx, "pdc") .. " muestras (esperado 105 ms a la frecuencia del dispositivo: 4631 a 44,1 kHz, 5040 a 48 kHz)")
    -- Lo que no deberia haberse movido (un clic en la ventana abierta lo cambiaria).
    for _, pname in ipairs({ "Disparo", "Interacción", "Etapa 1 Posición", "Etapa 1 Forma", "Etapa 1 División", "Alineación Delay" }) do
      local p = findParam(bassTrack, fx, pname)
      local _, text = reaper.TrackFX_GetFormattedParamValue(bassTrack, fx, p, "")
      log("    " .. pname .. " = " .. text)
    end
    render("wet_" .. tag)
    set(bassTrack, fx, "Mezcla Dry/Wet", 0.0)
  end)

  step(1.0, function()
    render("dry_" .. tag)                        -- debe ser el bajo original, sin desplazar

    -- Estado: copiar el efecto a otra pista (el DAW guarda y carga su estado) y comparar todos los valores.
    reaper.InsertTrackAtIndex(2, false)
    local other = reaper.GetTrack(0, 2)
    reaper.TrackFX_CopyToTrack(bassTrack, fx, other, 0, false)
    local different = 0
    for p = 0, reaper.TrackFX_GetNumParams(bassTrack, fx) - 1 do
      local a = reaper.TrackFX_GetParamNormalized(bassTrack, fx, p)
      local b = reaper.TrackFX_GetParamNormalized(other, 0, p)
      if math.abs(a - b) > 1e-6 then
        different = different + 1
        local _, pname = reaper.TrackFX_GetParamName(bassTrack, fx, p, "")
        log(string.format("    distinto: %d %s (%f -> %f)", p, pname, a, b))
      end
    end
    log("ESTADO copiado a otra pista | " .. name .. " | parametros distintos: " .. different)
    reaper.DeleteTrack(other)
    set(bassTrack, fx, "Mezcla Dry/Wet", 1.0)    -- despues de comparar: en CLAP el cambio llega al plugin con un bloque de retraso
  end)

  step(0.5, function()
    set(bassTrack, fx, "Disparo", 0.0)
    set(bassTrack, fx, "Interacción", 0.0)
  end)

  step(1.5, function()
    log("PDC de vuelta en Sync | " .. name .. " | " .. config(bassTrack, fx, "pdc") .. " muestras (esperado 0)")
    reaper.TrackFX_Show(bassTrack, fx, 2)       -- cerrar la ventana
    reaper.TrackFX_Delete(bassTrack, fx)
  end)
end

step(0.5, function()
  render("sin_plugin")
  log("FIN")
  out:close()
end)

local current, readyAt = 1, reaper.time_precise() + 1.0
local function tick()
  if current > #steps then return end
  if reaper.time_precise() >= readyAt then
    local s = steps[current]
    local ok, err = pcall(s.fn)
    if not ok then log("ERROR en el paso " .. current .. ": " .. tostring(err)) end
    current = current + 1
    if steps[current] then readyAt = reaper.time_precise() + s.wait end
  end
  reaper.defer(tick)
end
reaper.defer(tick)
