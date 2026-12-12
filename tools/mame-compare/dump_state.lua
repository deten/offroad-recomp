-- MAME autoboot script: writes per-frame machine state in the layout that
-- offroad-headless writes when OFFROAD_STATEDUMP is set.
--
--   DUMP_OUT=mame.bin DUMP_FRAMES=6000 mame offroad -rompath <dir> \
--       -autoboot_script dump_state.lua -video none -sound none -nothrottle \
--       -seconds_to_run 200 -nvram_directory <empty dir>
--
-- Record per frame: master RAM E000-EFFF, slave RAM E000-EFFF, video RAM (64 KB),
-- palette RAM (1 KB), xscroll (LE16), yscroll (LE16), gfxbank (1 byte).

local out = io.open(os.getenv("DUMP_OUT"), "wb")
local frames = tonumber(os.getenv("DUMP_FRAMES") or "600")
local master = manager.machine.devices[":master"].spaces["program"]
local slave = manager.machine.devices[":slave"].spaces["program"]
local items = manager.machine.devices[":"].items
local vram = emu.item(items["0/m_video_ram"])
local xs = emu.item(items["0/m_xscroll"])
local ys = emu.item(items["0/m_yscroll"])
local gb = emu.item(items["0/m_gfxbank"])
local pal = manager.machine.memory.shares[":palette"]
local n = 0

frame_sub = emu.add_machine_frame_notifier(function()
    out:write(master:read_range(0xe000, 0xefff, 8))
    out:write(slave:read_range(0xe000, 0xefff, 8))
    out:write(vram:read_block(0, 0x10000))
    local p = {}
    for i = 0, 1023 do p[#p + 1] = string.char(pal:read_u8(i)) end
    out:write(table.concat(p))
    local x, y = xs:read(0), ys:read(0)
    out:write(string.char(x & 0xff, (x >> 8) & 0xff, y & 0xff, (y >> 8) & 0xff, gb:read(0) & 0xff))
    n = n + 1
    if n >= frames then
        out:close()
        manager.machine:exit()
    end
end)
