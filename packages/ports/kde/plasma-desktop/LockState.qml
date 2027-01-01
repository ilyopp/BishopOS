pragma Singleton

import QtQuick

Item {
    id: state

    property var engine: null
    property string word
    property bool ask: false
    property bool over: false
    property bool wrong: false
    property bool sent: false
    property bool free: false

    function wake() {
        if (!ask) {
            ask = true;
            engine.startAuthenticating();
        }
        idle.restart();
    }

    function rest() {
        if (sent)
            return;
        word = "";
        wrong = false;
        ask = false;
        engine.stopAuthenticating();
    }

    function answer() {
        if (!sent)
            return;
        if (!engine.busy && !engine.inPasswordDelay && engine.promptForSecret !== "") {
            engine.respond(word);
        } else {
            engine.startAuthenticating();
            waiting.start();
        }
    }

    Timer {
        id: waiting
        interval: 100
        onTriggered: state.answer()
    }

    Timer {
        interval: 10000
        running: state.sent
        onTriggered: {
            state.sent = false;
            state.rest();
        }
    }

    Timer {
        id: idle
        interval: 10000
        onTriggered: state.word === "" ? state.rest() : restart()
    }

    Timer {
        interval: 1000
        repeat: true
        running: state.ask && !state.free && !state.sent
        onTriggered: state.engine.startAuthenticating()
    }

    Connections {
        target: state.engine
        function onFailed(kind) {
            if (kind != 0)
                return;
            state.sent = false;
            state.word = "";
            state.wrong = true;
            state.engine.startAuthenticating();
            idle.restart();
        }
        function onSucceeded() {
            state.engine.stopAuthenticating();
            if (state.engine.hadPrompt)
                Qt.quit();
            else
                state.free = true;
        }
    }
}
