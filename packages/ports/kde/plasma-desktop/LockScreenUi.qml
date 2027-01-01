import QtQuick
import org.kde.kscreenlocker as ScreenLocker
import org.kde.plasma.private.keyboardindicator as KeyboardIndicator
import org.kde.plasma.private.sessions

MouseArea {
    id: ui

    property bool moved: false

    hoverEnabled: true
    onExited: LockState.over = false
    onPositionChanged: mouse => {
        LockState.over = page.arrow(mouse.x, mouse.y);
        if (moved)
            LockState.wake();
        moved = true;
    }
    onClicked: mouse => {
        if (LockState.ask && page.arrow(mouse.x, mouse.y))
            ui.submit();
        LockState.wake();
        word.forceActiveFocus();
    }

    function submit() {
        if (LockState.free) {
            Qt.quit();
        } else if (!LockState.sent && (LockState.word !== "" || page.open)) {
            LockState.sent = true;
            LockState.wrong = false;
            LockState.answer();
        }
    }

    ScreenLocker.BishopLock {
        id: page

        anchors.fill: parent
        dots: Array.from(LockState.word).length
        ask: LockState.ask
        wrong: LockState.wrong
        caps: capsLock.locked
        over: LockState.over
    }

    TextInput {
        id: word

        width: 1
        height: 1
        opacity: 0
        focus: true
        echoMode: TextInput.Password
        cursorVisible: false
        inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
        text: LockState.word
        onTextEdited: {
            LockState.word = text;
            LockState.wrong = false;
            LockState.wake();
        }
        Keys.onPressed: event => {
            const enter = event.key === Qt.Key_Return || event.key === Qt.Key_Enter;
            event.accepted = enter || event.key === Qt.Key_Escape || (event.key === Qt.Key_Space && !LockState.ask);
            if (event.key === Qt.Key_Escape) {
                LockState.rest();
                return;
            }
            if (enter && LockState.ask)
                ui.submit();
            LockState.wake();
        }

        Connections {
            target: LockState
            function onWordChanged() {
                if (word.text !== LockState.word)
                    word.text = LockState.word;
            }
        }
    }

    KeyboardIndicator.KeyState {
        id: capsLock
        key: Qt.Key_CapsLock
    }

    SessionManagement {
        onAboutToSuspend: LockState.rest()
    }

    Component.onCompleted: {
        LockState.engine = authenticator;
        word.forceActiveFocus();
    }
}
