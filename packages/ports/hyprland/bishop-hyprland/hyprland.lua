local tools = "/usr/lib/bishop-hyprland/"
local light = os.getenv("BISHOP_THEME") == "light"

hl.monitor({ output = "", mode = "preferred", position = "auto", scale = "auto" })

hl.on("hyprland.start", function()
	hl.exec_cmd("swaybg -m fill -i /usr/share/backgrounds/bishop/" .. (light and "light" or "dark") .. ".png")
	hl.exec_cmd("mitre")
	hl.exec_cmd("pipewire")
	hl.exec_cmd("sleep 1 && wireplumber")
	hl.exec_cmd("pipewire -c pipewire-pulse.conf")
	hl.exec_cmd("/usr/lib/polkit-ask/polkit-ask")
	hl.exec_cmd("mako -c /etc/xdg/bishop-hyprland/" .. (light and "light/" or "") .. "mako.conf")
	hl.exec_cmd("swayidle -w timeout 600 '" .. tools .. "keys lock' timeout 660 '" .. tools .. "keys off' resume '" .. tools .. "keys on' before-sleep '" .. tools .. "keys lock' lock '" .. tools .. "keys lock'")
end)

hl.config({
	general = {
		gaps_in = 4,
		gaps_out = 8,
		border_size = 1,
		col = { active_border = light and "rgba(6b7078ff)" or "rgba(8f9398ff)", inactive_border = light and "rgba(c3c6c8ff)" or "rgba(303338ff)" },
		layout = "dwindle",
	},
	decoration = {
		rounding = 8,
		shadow = { enabled = true, range = 16, render_power = 3, color = 0x66000000 },
		blur = { enabled = true, size = 6, passes = 2 },
	},
	animations = { enabled = true },
	dwindle = { preserve_split = true },
	misc = { force_default_wallpaper = 0, disable_hyprland_logo = true, background_color = light and "rgb(e2e3e2)" or "rgb(0d0e0f)" },
	ecosystem = { no_update_news = true, no_donation_nag = true },
	input = {
		kb_layout = os.getenv("XKB_DEFAULT_LAYOUT") or "us",
		kb_variant = os.getenv("XKB_DEFAULT_VARIANT") or "",
		follow_mouse = 1,
		touchpad = { natural_scroll = true },
	},
})

hl.curve("glide", { type = "bezier", points = { { 0.23, 1 }, { 0.32, 1 } } })
hl.animation({ leaf = "global", enabled = true, speed = 3, bezier = "glide" })
hl.animation({ leaf = "windowsIn", enabled = true, speed = 3, bezier = "glide", style = "popin 92%" })
hl.animation({ leaf = "windowsOut", enabled = true, speed = 2, bezier = "glide", style = "popin 92%" })
hl.animation({ leaf = "workspaces", enabled = true, speed = 3, bezier = "glide", style = "slide" })
hl.animation({ leaf = "layers", enabled = true, speed = 2, bezier = "glide", style = "fade" })

hl.layer_rule({ name = "bar", match = { namespace = "mitre" }, blur = true })
hl.window_rule({ name = "help", match = { title = "^(Shortcuts|Web browser)$" }, float = true })
hl.gesture({ fingers = 3, direction = "horizontal", action = "workspace" })

local function run(keys, command, how) hl.bind(keys, hl.dsp.exec_cmd(command), how) end

run("SUPER + Return", "foot")
run("SUPER + D", "fuzzel")
run("SUPER + E", "thunar")
run("SUPER + B", tools .. "keys web")
run("SUPER + L", tools .. "keys lock")
run("SUPER + Escape", tools .. "menu")
run("SUPER + F1", tools .. "keys help")
run("Print", tools .. "shot")
run("SHIFT + Print", tools .. "shot area")

hl.bind("SUPER + SHIFT + Q", hl.dsp.window.close())
hl.bind("SUPER + SHIFT + C", hl.dsp.reload_config())
hl.bind("SUPER + SHIFT + E", hl.dsp.exit())
hl.bind("SUPER + F", hl.dsp.window.fullscreen())
hl.bind("SUPER + space", hl.dsp.window.float({ action = "toggle" }))
hl.bind("SUPER + mouse:272", hl.dsp.window.drag(), { mouse = true })
hl.bind("SUPER + mouse:273", hl.dsp.window.resize(), { mouse = true })
hl.bind("SUPER + mouse_down", hl.dsp.focus({ workspace = "e+1" }))
hl.bind("SUPER + mouse_up", hl.dsp.focus({ workspace = "e-1" }))

for _, way in ipairs({ "left", "right", "up", "down" }) do
	hl.bind("SUPER + " .. way, hl.dsp.focus({ direction = way }))
	hl.bind("SUPER + SHIFT + " .. way, hl.dsp.window.move({ direction = way }))
end

for i = 1, 9 do
	hl.bind("SUPER + code:" .. i + 9, hl.dsp.focus({ workspace = i }))
	hl.bind("SUPER + SHIFT + code:" .. i + 9, hl.dsp.window.move({ workspace = i }))
end

hl.bind("SUPER + R", hl.dsp.submap("resize"))
hl.define_submap("resize", function()
	hl.bind("left", hl.dsp.window.resize({ x = -20, y = 0, relative = true }), { repeating = true })
	hl.bind("right", hl.dsp.window.resize({ x = 20, y = 0, relative = true }), { repeating = true })
	hl.bind("up", hl.dsp.window.resize({ x = 0, y = -20, relative = true }), { repeating = true })
	hl.bind("down", hl.dsp.window.resize({ x = 0, y = 20, relative = true }), { repeating = true })
	hl.bind("Return", hl.dsp.submap("reset"))
	hl.bind("Escape", hl.dsp.submap("reset"))
end)

local held, once = { locked = true, repeating = true }, { locked = true }
run("XF86AudioRaiseVolume", tools .. "keys sound+", held)
run("XF86AudioLowerVolume", tools .. "keys sound-", held)
run("XF86AudioMute", tools .. "keys mute", once)
run("XF86AudioMicMute", "wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle", once)
run("XF86MonBrightnessUp", tools .. "keys light+", held)
run("XF86MonBrightnessDown", tools .. "keys light-", held)
run("XF86AudioPlay", "playerctl play-pause", once)
run("XF86AudioPause", "playerctl play-pause", once)
run("XF86AudioNext", "playerctl next", once)
run("XF86AudioPrev", "playerctl previous", once)
