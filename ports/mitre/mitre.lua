bar {
	position = "top",
	height = 28,
	color = "#111214",
	text = "#d6d8dc",
	font = "sans 10",
	left = { workspaces() },
	center = { title() },
	right = { network(), volume(), battery(), clock("%d/%m  %H:%M") },
}
