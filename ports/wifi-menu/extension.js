import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import St from 'gi://St';

import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Dialog from 'resource:///org/gnome/shell/ui/dialog.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as ModalDialog from 'resource:///org/gnome/shell/ui/modalDialog.js';
import * as PopupMenu from 'resource:///org/gnome/shell/ui/popupMenu.js';
import {QuickMenuToggle, SystemIndicator} from 'resource:///org/gnome/shell/ui/quickSettings.js';

Gio._promisify(Gio.Subprocess.prototype, 'communicate_utf8_async');

const french = (GLib.getenv('LANG') ?? '').startsWith('fr');
const say = (english, translated) => french ? translated : english;

async function run(argv, input = null) {
	const flags = Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_PIPE |
		(input === null ? 0 : Gio.SubprocessFlags.STDIN_PIPE);
	const child = Gio.Subprocess.new(argv, flags);
	const [out, err] = await child.communicate_utf8_async(input, null);
	return {out, err, ok: child.get_successful()};
}

function waves(level) {
	const name = level > 75 ? 'excellent' : level > 50 ? 'good' : level > 25 ? 'ok' : 'weak';
	return `network-wireless-signal-${name}-symbolic`;
}

const PasswordDialog = GObject.registerClass(
class PasswordDialog extends ModalDialog.ModalDialog {
	_init(name, join) {
		super._init({styleClass: 'prompt-dialog'});
		const entry = new St.PasswordEntry({style_class: 'prompt-dialog-password-entry', can_focus: true, x_expand: true});
		const accept = () => {
			const word = entry.text;
			this.close();
			join(word);
		};
		const content = new Dialog.MessageDialogContent({title: name, description: say('Password of this network', 'Mot de passe de ce réseau')});
		content.add_child(entry);
		this.contentLayout.add_child(content);
		entry.clutter_text.connect('activate', accept);
		this.setInitialKeyFocus(entry);
		this.addButton({label: say('Cancel', 'Annuler'), action: () => this.close(), key: Clutter.KEY_Escape});
		this.addButton({label: say('Join', 'Se connecter'), action: accept, default: true});
	}
});

const WifiToggle = GObject.registerClass(
class WifiToggle extends QuickMenuToggle {
	_init(indicator) {
		super._init({title: 'Wi-Fi', toggleMode: false});
		this._indicator = indicator;
		this._section = new PopupMenu.PopupMenuSection();
		this.menu.setHeader('network-wireless-symbolic', 'Wi-Fi');
		this.menu.addMenuItem(this._section);
		this.menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem());
		this._leave = this.menu.addAction(say('Disconnect', 'Déconnecter'), () => this._off().catch(logError));
		this.menu.connect('open-state-changed', (_menu, open) => {
			if (open)
				this._look().catch(logError);
		});
		this.connect('clicked', () => this.menu.open());
	}

	show_state(kind, radio, level, name) {
		this.visible = radio;
		this.checked = kind === 'wifi';
		this.subtitle = this._joining ?? (name || null);
		this.iconName = kind === 'wifi' ? waves(level) : 'network-wireless-offline-symbolic';
		this._leave.visible = name !== '';
		this._current = name;
	}

	_message(text) {
		this._section.removeAll();
		this._section.addMenuItem(new PopupMenu.PopupMenuItem(text, {reactive: false}));
	}

	async _look() {
		if (this._looking)
			return;
		this._looking = true;
		if (this._section.isEmpty())
			this._message(say('Looking for networks…', 'Recherche des réseaux…'));
		try {
			const {out} = await run(['doas', '-n', 'wifi', 'list']);
			if (this._gone)
				return;
			this._message(say('No network in range', 'Aucun réseau à portée'));
			const found = out.split('\n').map(line => line.match(/^(-?\d+)\t([a-z]+)\t([a-z]+)\t(.+)$/)).filter(part => part);
			if (found.length)
				this._section.removeAll();
			for (const [, signal, lock, state, name] of found.slice(0, 12)) {
				const item = new PopupMenu.PopupImageMenuItem(name, waves((parseInt(signal) + 90) * 2));
				if (name === this._current)
					item.setOrnament(PopupMenu.Ornament.CHECK);
				else
					item.connect('activate', () => this._choose(name, lock === 'locked' && state === 'new'));
				this._section.addMenuItem(item);
			}
		} finally {
			this._looking = false;
		}
	}

	_choose(name, ask) {
		if (this._joining)
			return;
		if (ask)
			new PasswordDialog(name, word => this._join(name, word).catch(logError)).open();
		else
			this._join(name, '').catch(logError);
	}

	async _join(name, word) {
		this._joining = say('Joining…', 'Connexion…');
		this.subtitle = this._joining;
		try {
			const {err, ok} = await run(['doas', '-n', 'wifi', 'connect', name], `${word}\n`);
			if (!ok) {
				Main.notify(name, /wrong password|8 to 63/.test(err)
					? say('Wrong password', 'Mot de passe refusé')
					: say('The network does not answer', 'Le réseau ne répond pas'));
			}
		} finally {
			this._joining = null;
			await this._indicator.refresh();
		}
	}

	async _off() {
		await run(['doas', '-n', 'wifi', 'off']);
		await this._indicator.refresh();
	}

	destroy() {
		this._gone = true;
		super.destroy();
	}
});

const NetworkIndicator = GObject.registerClass(
class NetworkIndicator extends SystemIndicator {
	_init() {
		super._init();
		this._icon = this._addIndicator();
		this._toggle = new WifiToggle(this);
		this.quickSettingsItems.push(this._toggle);
		this._timer = GLib.timeout_add_seconds(GLib.PRIORITY_LOW, 5, () => {
			this.refresh().catch(logError);
			return GLib.SOURCE_CONTINUE;
		});
		this.refresh().catch(logError);
	}

	async refresh() {
		const {out} = await run(['/usr/lib/wifi-menu/state']);
		if (this._gone)
			return;
		const [kind, radio, level, ...name] = out.replace(/\n$/, '').split('\t');
		this._icon.icon_name = kind === 'wired' ? 'network-wired-symbolic'
			: kind === 'wifi' ? waves(parseInt(level))
				: radio === 'yes' ? 'network-wireless-offline-symbolic' : 'network-offline-symbolic';
		this._toggle.show_state(kind, radio === 'yes', parseInt(level), name.join('\t'));
	}

	destroy() {
		this._gone = true;
		GLib.source_remove(this._timer);
		this.quickSettingsItems.forEach(item => item.destroy());
		super.destroy();
	}
});

export default class WifiExtension extends Extension {
	enable() {
		this._indicator = new NetworkIndicator();
		Main.panel.statusArea.quickSettings.addExternalIndicator(this._indicator);
	}

	disable() {
		this._indicator?.destroy();
		this._indicator = null;
	}
}
