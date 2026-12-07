-- SPDX-License-Identifier: Apache-2.0
-- Wire to M22759/32 (crosslinked ETFE, tin-coated copper, light weight), single colour (SPEC LIB-09).
--
-- Part number: M22759/32-<AWG>-<colour code>, colour code per MIL-STD-104 (0 black ... 9 white).
-- Example: M22759/32-22-2 is 22 AWG red.
--
-- PRELIMINARY (milestone M0): ratings and the gauge list are to be verified against the M22759/32 slash
-- sheet when the wire library is completed in milestone M1; striped colours and outer diameters come then.

local gauges = { "26", "24", "22", "20", "18", "16", "14", "12" }
local colours = {
  ["0"] = { code = "BK", name = "black" },
  ["1"] = { code = "BN", name = "brown" },
  ["2"] = { code = "RD", name = "red" },
  ["3"] = { code = "OG", name = "orange" },
  ["4"] = { code = "YE", name = "yellow" },
  ["5"] = { code = "GN", name = "green" },
  ["6"] = { code = "BU", name = "blue" },
  ["7"] = { code = "VT", name = "violet" },
  ["8"] = { code = "GY", name = "grey" },
  ["9"] = { code = "WH", name = "white" },
}

local gaugeSet = {}
for _, g in ipairs(gauges) do gaugeSet[g] = true end

local colourValues = {}
for i = 0, 9 do
  local k = tostring(i)
  colourValues[#colourValues + 1] = { value = k, label = k .. " " .. colours[k].name }
end

local function check(o)
  if not gaugeSet[o.awg] or not colours[o.color] then error("invalid options", 3) end
end

return {
  id = "m22759_32",
  family = "M22759/32",
  kind = "wire",
  manufacturer = "MIL-spec (various)",
  description = "Wire, crosslinked ETFE, tin-coated copper, light weight, 150 C, 600 V",
  options = {
    { key = "awg", label = "Gauge (AWG)", values = gauges },
    { key = "color", label = "Colour", values = colourValues },
  },
  examples = { "M22759/32-22-2", "M22759/32-20-0", "M22759/32-24-9" },

  decode = function(pn)
    local awg, color = string.match(pn, "^M22759/32%-(%d+)%-(%d)$")
    if not awg or not gaugeSet[awg] then return nil end
    return { awg = awg, color = color }
  end,

  encode = function(o)
    check(o)
    return "M22759/32-" .. o.awg .. "-" .. o.color
  end,

  build = function(o)
    check(o)
    local c = colours[o.color]
    return {
      mpn = "M22759/32-" .. o.awg .. "-" .. o.color,
      description = string.format("Wire M22759/32, %s AWG, XL-ETFE, tin-coated copper, %s", o.awg, c.name),
      attributes = {
        awg = tonumber(o.awg),
        color = c.code,
        insulation = "XL-ETFE",
        conductor = "tin-coated copper",
        temperature_max_c = 150,
        voltage_v = 600,
      },
    }
  end,
}
