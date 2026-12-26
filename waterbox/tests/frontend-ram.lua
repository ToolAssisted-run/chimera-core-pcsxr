-- Frontend test script for the PCSX-Reloaded package: boots the core inside
-- headless Chimera for a fixed number of frames with nothing pressed, checks
-- CPU registers, memory domains, and optional memory callbacks, and writes
-- Main RAM (and optionally SPU RAM) for byte-for-byte comparison with run-native.
--
-- Job file (path in MINIHAWK_JOB):
--   frames=<number of frames to advance>
--   out=<path to write Main RAM dump>
--   spu_out=<optional path to write SPU RAM dump>
--   meta=<path to write result metadata>
--   shot=<optional path to write a PNG screenshot>
--   watch=1 (optional: attach memory write and exec callbacks and count hits)

local DOMAIN = "Main RAM"

local function writeAll(path, data)
	local f = assert(io.open(path, "wb"))
	f:write(data)
	f:close()
end

local function dumpDomain(domName, outPath)
	memory.usememorydomain(domName)
	local sz = memory.getcurrentmemorydomainsize()
	local bytes = memory.read_bytes_as_array(0, sz, domName)
	local chunks = {}
	for i = 1, #bytes do
		chunks[i] = string.char(bytes[i])
	end
	writeAll(outPath, table.concat(chunks))
	return sz, memory.hash_region(0, sz, domName)
end

local meta = {}
local function finish(status, detail)
	local lines = {
		"status=" .. status,
		"detail=" .. (detail or ""),
		"frames=" .. (meta.frames or 0),
		"lag=" .. (meta.lag or 0),
		"ramsize=" .. (meta.ramsize or 0),
		"ramhash=" .. (meta.ramhash or ""),
		"spuhash=" .. (meta.spuhash or ""),
		"pc=" .. (meta.pc or 0),
		"width=" .. (meta.width or 0),
		"height=" .. (meta.height or 0),
		"write_hits=" .. (meta.write_hits or 0),
		"exec_hits=" .. (meta.exec_hits or 0),
	}
	if meta.metaPath then
		writeAll(meta.metaPath, table.concat(lines, "\n") .. "\n")
	end
	client.exit()
end

local function main()
	local jobPath = os.getenv("MINIHAWK_JOB")
	if jobPath == nil then
		error("MINIHAWK_JOB env var not set")
	end
	local job = {}
	for line in io.lines(jobPath) do
		local k, v = line:match("^([^=]+)=(.*)$")
		if k then job[k] = v end
	end
	meta.metaPath = job.meta

	if emu.getcorename() ~= "PCSX-Reloaded" then
		finish("ERROR", "wrong core: " .. tostring(emu.getcorename()))
		return
	end

	pcall(function() client.speedmode(6400) end)
	pcall(function() client.invisibleemulation(true) end)

	local write_hits = 0
	local exec_hits = 0
	local ids = {}
	if job.watch == "1" then
		ids[#ids + 1] = event.on_bus_write(function(addr, val, flags)
			write_hits = write_hits + 1
		end, 0x20000, "test_write", "Main RAM")
		ids[#ids + 1] = event.on_bus_exec(function(addr, val, flags)
			exec_hits = exec_hits + 1
		end, 0x10000, "test_exec", "Main RAM")
	end

	local frames = tonumber(job.frames) or 120
	for _ = 1, frames do
		emu.frameadvance()
	end

	for _, id in ipairs(ids) do
		pcall(function() event.unregisterbyid(id) end)
	end

	meta.frames = emu.framecount()
	meta.lag = emu.lagcount()
	meta.write_hits = write_hits
	meta.exec_hits = exec_hits
	pcall(function() meta.width = client.bufferwidth() end)
	pcall(function() meta.height = client.bufferheight() end)
	pcall(function() meta.pc = emu.getregister("PC") end)

	if job.shot ~= nil and job.shot ~= "" then
		client.screenshot(job.shot)
	end

	meta.ramsize, meta.ramhash = dumpDomain(DOMAIN, job.out)
	if job.spu_out ~= nil and job.spu_out ~= "" then
		local _, spuhash = dumpDomain("SPU RAM", job.spu_out)
		meta.spuhash = spuhash
	end

	finish("OK", "")
end

local ok, err = xpcall(main, debug.traceback)
if not ok then
	finish("ERROR", (tostring(err):gsub("%s+", " ")))
end
