if [ -z "$WAYLAND_DISPLAY$DISPLAY" ] && [ "$(id -u)" != 0 ] && [ -r /etc/session ] && [ "$BISHOP_SESSION" != none ]; then
	case $(tty) in
	/dev/tty[0-9]*)
		session=$BISHOP_SESSION
		[ -n "$session" ] || read -r session < /etc/session
		set -f
		if $session > "$XDG_RUNTIME_DIR/session.log" 2>&1; then
			exit
		fi
		set +f
		echo "$session stopped with an error, see $XDG_RUNTIME_DIR/session.log"
		;;
	esac
fi
unset BISHOP_SESSION
