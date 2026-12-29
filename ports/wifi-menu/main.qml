import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.plasma.components as PlasmaComponents
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.extras as PlasmaExtras
import org.kde.plasma.plasmoid
import org.kde.plasma.plasma5support as Support

PlasmoidItem {
    id: root

    property string kind: "none"
    property bool radio: false
    property int signalLevel: 0
    property string current: ""
    property string note: ""
    property bool looking: false
    property bool joining: false
    property var networks: []
    readonly property bool french: Qt.locale().name.startsWith("fr")

    function say(english, translated) {
        return french ? translated : english;
    }

    function quoted(text) {
        return "'" + text.replace(/'/g, "'\\''") + "'";
    }

    function step(level) {
        return Math.min(100, Math.round(level / 20) * 20);
    }

    function look() {
        if (radio && !looking && !joining) {
            looking = true;
            shell.start("doas -n wifi list 2> /dev/null", showList);
        }
    }

    function showState(out) {
        const part = out.replace(/\n$/, "").split("\t");
        if (part.length < 4)
            return;
        kind = part[0];
        radio = part[1] === "yes";
        signalLevel = parseInt(part[2]) || 0;
        current = part.slice(3).join("\t");
    }

    function showList(out) {
        const found = [];
        for (const line of out.split("\n")) {
            const part = line.match(/^(-?\d+)\t([a-z]+)\t([a-z]+)\t(.+)$/);
            if (part)
                found.push({
                    level: Math.max(0, Math.min(100, (parseInt(part[1]) + 90) * 2)),
                    locked: part[2] === "locked",
                    known: part[3] !== "new",
                    name: part[4]
                });
        }
        networks = found;
        looking = false;
    }

    function join(network) {
        if (joining)
            return;
        const how = network.locked && !network.known ? "locked" : "known";
        const prompt = say("Password of ", "Mot de passe de ") + network.name + ":";
        joining = true;
        note = say("Joining ", "Connexion à ") + network.name + "…";
        shell.start("/usr/lib/wifi-menu/join " + quoted(network.name) + " " + how + " " + quoted(prompt), out => {
            joining = false;
            note = /refused/.test(out) ? say("Wrong password", "Mot de passe refusé")
                : /failed/.test(out) ? say("The network does not answer", "Le réseau ne répond pas") : "";
            if (note)
                expanded = true;
            shell.start("/usr/lib/wifi-menu/state", showState);
            look();
        });
    }

    Plasmoid.icon: kind === "wired" ? "network-wired-activated"
        : kind === "wifi" ? "network-wireless-" + step(signalLevel)
        : radio ? "network-wireless-disconnected" : "network-wired-unavailable"
    Plasmoid.status: PlasmaCore.Types.ActiveStatus
    toolTipMainText: kind === "wired" ? say("Wired connection", "Connexion filaire")
        : current !== "" ? current : say("No network", "Pas de réseau")
    toolTipSubText: note
    onExpandedChanged: if (root.expanded) look()

    Support.DataSource {
        id: shell

        property var waiting: ({})

        function start(command, done) {
            waiting[command] = done;
            connectSource(command);
        }

        engine: "executable"
        onNewData: (source, data) => {
            const done = waiting[source];
            delete waiting[source];
            disconnectSource(source);
            if (done)
                done(data.stdout);
        }
    }

    Timer {
        interval: 5000
        repeat: true
        running: true
        triggeredOnStart: true
        onTriggered: shell.start("/usr/lib/wifi-menu/state", root.showState)
    }

    fullRepresentation: PlasmaExtras.Representation {
        Layout.minimumWidth: Kirigami.Units.gridUnit * 18
        Layout.minimumHeight: Kirigami.Units.gridUnit * 18
        collapseMarginsHint: true

        header: PlasmaExtras.PlasmoidHeading {
            visible: root.radio

            RowLayout {
                anchors.fill: parent

                PlasmaComponents.Label {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    text: root.note || root.current || root.say("Wi-Fi", "Wi-Fi")
                    textFormat: Text.PlainText
                }

                PlasmaComponents.ToolButton {
                    visible: root.current !== ""
                    icon.name: "network-disconnect"
                    text: root.say("Disconnect", "Déconnecter")
                    onClicked: shell.start("doas -n wifi off", () => shell.start("/usr/lib/wifi-menu/state", root.showState))
                }

                PlasmaComponents.ToolButton {
                    enabled: !root.looking
                    display: PlasmaComponents.AbstractButton.IconOnly
                    icon.name: "view-refresh"
                    text: root.say("Look again", "Chercher à nouveau")
                    onClicked: root.look()
                }
            }
        }

        contentItem: PlasmaComponents.ScrollView {
            ListView {
                clip: true
                model: root.networks
                delegate: PlasmaComponents.ItemDelegate {
                    required property var modelData

                    width: ListView.view.width
                    highlighted: modelData.name === root.current
                    icon.name: "network-wireless-" + root.step(modelData.level) + (modelData.locked ? "-locked" : "")
                    text: modelData.name
                    onClicked: if (!highlighted) root.join(modelData)
                }

                PlasmaExtras.PlaceholderMessage {
                    anchors.centerIn: parent
                    width: parent.width - Kirigami.Units.gridUnit * 2
                    visible: root.networks.length === 0
                    text: !root.radio ? root.toolTipMainText
                        : root.looking ? root.say("Looking for networks…", "Recherche des réseaux…")
                        : root.say("No network in range", "Aucun réseau à portée")
                }
            }
        }
    }
}
