// drand - a Basecamp view over the drand_core module: drand quicknet rounds on Logos Delivery.
//
// Pure QML. Every call goes to drand_core through callVia (logos.callModuleAsync; never a blocking
// call in a view). The view renders drand_core.snapshot(), polled every 3 s (one quicknet period)
// and refreshed on the stateChanged event; lists are only rebuilt when their part changed.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

Item {
    id: root
    width: 980
    height: 760

    // ── colours: design-system tokens with fallbacks (a missing token is undefined, not fatal)
    function tok(v, fb) { return (v === undefined || v === null) ? fb : v }
    readonly property var pal: (typeof Theme !== "undefined" && Theme.palette) ? Theme.palette : ({})
    readonly property color cBg: tok(pal.background, "#141416")
    readonly property color cSurface: tok(pal.surface, "#1c1c20")
    readonly property color cRaised: tok(pal.surfaceRaised, "#26262c")
    readonly property color cText: tok(pal.text, "#ececf1")
    readonly property color cSub: tok(pal.textSecondary, "#a8a8b3")
    readonly property color cFaint: tok(pal.textTertiary, "#74747f")
    readonly property color cLine: tok(pal.borderHairline, "#2e2e36")
    readonly property color cAccent: tok(pal.primary, "#ff7a3d")
    readonly property color cOk: tok(pal.success, "#5fbf7f")
    readonly property color cWarn: tok(pal.warning, "#e0b04a")
    readonly property color cBad: tok(pal.error, "#ef6f6c")
    readonly property string mono: "monospace"

    // ── core bridge
    readonly property string coreName: "drand_core"
    readonly property string viewVersion: "0.3.3"   // keep equal to ui/metadata.json
    readonly property int callTimeoutMs: 20000
    function _deliver(cb, raw) {
        if (!cb) return
        try { cb(raw === undefined || raw === null ? "" : raw) } catch (e) { console.warn("drand view: callback error: " + e) }
    }
    function callVia(module, method, args, cb) {
        var a = args || []
        if (typeof logos === "undefined" || logos === null) { Qt.callLater(function () { root._deliver(cb, "") }); return }
        if (typeof logos.callModuleAsync === "function") {
            try { logos.callModuleAsync(module, method, a, function (res) { root._deliver(cb, res) }, root.callTimeoutMs) }
            catch (e) { Qt.callLater(function () { root._deliver(cb, "") }) }
            return
        }
        Qt.callLater(function () {
            var raw = ""
            try { raw = (typeof logos.callModule === "function") ? logos.callModule(module, method, a) : "" } catch (e) { raw = "" }
            root._deliver(cb, raw)
        })
    }
    function core(method, args, cb) { root.callVia(root.coreName, method, args, cb) }
    // Results may arrive as JSON, or JSON-quoted once or twice.
    function parse(raw) {
        var v = raw
        for (var i = 0; i < 3 && typeof v === "string"; i++) {
            var s = v.trim()
            if (s === "") return null
            try { v = JSON.parse(s) } catch (e) { return null }
        }
        return (v && typeof v === "object") ? v : null
    }

    // ── state, split into parts that change independently
    property var _seen: ({})
    function keep(name, v) {
        var s = JSON.stringify(v === undefined ? null : v)
        if (root._seen[name] === s) return
        root._seen[name] = s
        root[name] = v
    }
    property var node: ({})
    property var latest: null
    property var recent: []
    property var relay: ({})
    property var counters: ({})
    property var chain: ({})
    property var sealed: []
    // Plaintexts of sealed items that have opened, by id (the core never puts them in its state).
    property var openedById: ({})
    property var openingById: ({})
    property string version: ""
    property string topic: ""
    property int held: 0
    property bool coreSeen: false
    property int missedPolls: 0
    property bool busy: false
    property bool again: false
    property double busySince: 0
    // Local clock offset to the core's clock, so ages tick without polling.
    property double clockSkew: 0
    property double nowSecs: Date.now() / 1000

    function apply(o) {
        root.coreSeen = true
        root.missedPolls = 0
        if (o.now) root.clockSkew = o.now - Date.now() / 1000
        root.keep("node", o.node || {})
        root.keep("latest", o.latest || null)
        root.keep("recent", o.recent || [])
        root.keep("relay", o.relay || {})
        root.keep("counters", o.counters || {})
        root.keep("chain", o.chain || {})
        root.keep("sealed", o.sealed || [])
        root.openDue()
        root.version = o.version || ""
        root.topic = o.topic || ""
        root.held = o.held || 0
    }

    function refresh() {
        if (root.busy && Date.now() - root.busySince < 45000) { root.again = true; return }
        root.busy = true
        root.busySince = Date.now()
        root.core("snapshot", [], function (raw) {
            var o = root.parse(raw)
            if (o && o.ok) root.apply(o)
            else root.missedPolls++
            root.busy = false
            if (root.again) { root.again = false; root.refresh() }
        })
    }

    // Toast: every action reports how it went.
    property string toastText: ""
    property bool toastBad: false
    function toast(msg, bad) { root.toastText = msg; root.toastBad = !!bad; toastTimer.restart() }
    Timer { id: toastTimer; interval: 4000; onTriggered: root.toastText = "" }

    // act(method, args, okMsg, onOk): a mutation; the core answers with the fresh state or an error.
    property var acting: ({})
    function act(method, args, okMsg, onOk) {
        if (root.acting[method]) return
        var a = Object.assign({}, root.acting); a[method] = true; root.acting = a
        root.core(method, args, function (raw) {
            var b = Object.assign({}, root.acting); delete b[method]; root.acting = b
            var o = root.parse(raw)
            if (!o) { root.toast("No answer - is drand_core installed and loaded?", true); return }
            if (o.ok === false || o.error) { root.toast(o.error || "Failed", true); return }
            if (o.node) root.apply(o)
            if (okMsg) root.toast(okMsg, false)
            if (onOk) onOk(o)
        })
    }

    Timer { interval: 3000; running: true; repeat: true; onTriggered: root.refresh() }
    Timer { interval: 1000; running: true; repeat: true; onTriggered: root.nowSecs = Date.now() / 1000 + root.clockSkew }

    Connections {
        target: (typeof logos !== "undefined") ? logos : null
        ignoreUnknownSignals: true
        function onModuleEventReceived(moduleName, eventName, data) {
            if (moduleName === root.coreName && eventName === "stateChanged") {
                var o = root.parse(Array.isArray(data) ? data[0] : data)
                if (o && o.ok) root.apply(o)
            }
        }
    }
    Component.onCompleted: {
        if (typeof logos !== "undefined" && logos && typeof logos.onModuleEvent === "function") {
            try { logos.onModuleEvent(root.coreName, "stateChanged") } catch (e) {}
        }
        root.refresh()
    }

    // ── timelock
    function sealNow(text, minutes, onDone) {
        if (root.acting.seal) return
        var a = Object.assign({}, root.acting); a.seal = true; root.acting = a
        var done = function (msg, bad) { var b = Object.assign({}, root.acting); delete b.seal; root.acting = b; root.toast(msg, bad) }
        var t = Math.ceil(root.nowSecs + Math.max(0, minutes) * 60)
        root.core("roundAt", [String(t)], function (raw) {
            var o = root.parse(raw)
            if (!o || o.ok === false) { done(o && o.error ? o.error : "No answer - is drand_core 0.2 installed?", true); return }
            root.core("sealMine", [text, String(o.relayedRound)], function (raw2) {
                var s = root.parse(raw2)
                if (!s || s.ok === false) { done(s && s.error ? s.error : "Seal failed - is drand_core 0.3.2 installed?", true); return }
                done("Sealed to round #" + s.round + ", opens " + root.until(s.time) + " - it's under YOUR SEALED MESSAGES below and opens there by itself", false)
                if (onDone) onDone()
                root.refresh()
            })
        })
    }
    function openCipher(text, cb) {
        root.core("open", [text], function (raw) {
            var o = root.parse(raw)
            if (!o) { root.toast("No answer - is drand_core 0.2 installed?", true); return }
            cb(o)
            // The round is being fetched: ask again in a moment.
            if (o.pending) { retryOpen.cb = cb; retryOpen.text = text; retryOpen.restart() }
        })
    }
    Timer { id: retryOpen; interval: 2500; property var cb; property string text; onTriggered: root.openCipher(text, cb) }
    // Open every sealed item whose round is out (one request per item at a time).
    function openDue() {
        for (var i = 0; i < root.sealed.length; i++) {
            var it = root.sealed[i]
            if (root.openedById[it.id] !== undefined || root.openingById[it.id] || it.time > root.nowSecs) continue
            var g = Object.assign({}, root.openingById); g[it.id] = true; root.openingById = g
            root.openOne(it.id, it.ciphertext)
        }
    }
    function openOne(id, ct) {
        root.core("open", [ct], function (raw) {
            var o = root.parse(raw)
            var g2 = Object.assign({}, root.openingById); delete g2[id]; root.openingById = g2
            if (o && o.ok) { var m = Object.assign({}, root.openedById); m[id] = o.plaintext; root.openedById = m }
        })
    }

    // ── helpers
    function ago(t) {
        if (!t) return ""
        var s = Math.max(0, Math.round(root.nowSecs - t))
        if (s < 60) return s + " s ago"
        if (s < 3600) return Math.floor(s / 60) + " min ago"
        return Math.floor(s / 3600) + " h ago"
    }
    function until(t) {
        var s = Math.round(t - root.nowSecs)
        if (s <= 0) return "published"
        if (s < 60) return "in " + s + " s"
        if (s < 3600) return "in " + Math.floor(s / 60) + " min " + (s % 60) + " s"
        if (s < 86400) return "in " + Math.floor(s / 3600) + " h " + Math.floor((s % 3600) / 60) + " min"
        return "in " + Math.floor(s / 86400) + " d " + Math.floor((s % 86400) / 3600) + " h"
    }
    function ordinal(n) {
        n = n || 0
        if (n === 1) return "round"
        var t = n % 100, u = n % 10
        var suf = (t >= 11 && t <= 13) ? "th" : u === 1 ? "st" : u === 2 ? "nd" : u === 3 ? "rd" : "th"
        return n + suf + " round"
    }
    function stamp(t) { return t ? new Date(t * 1000).toLocaleString(Qt.locale(), "yyyy-MM-dd HH:mm:ss") : "" }
    function shortHex(h) { return h && h.length > 20 ? h.substr(0, 12) + "…" + h.substr(h.length - 8) : (h || "") }
    function srcLabel(s) { return s === "delivery" ? "Logos Delivery" : s === "relay" ? "relayed by this node" : s === "http" ? "drand HTTP" : s }
    function nodeLine() {
        var n = root.node || {}
        if (!root.coreSeen) return root.missedPolls > 2 ? "drand_core not reachable" : "Connecting to drand_core…"
        if (n.error) return "Delivery: " + n.error
        if (!n.started) return "Delivery node not started"
        if (!n.ready) return "Delivery: " + (n.status || "starting")
        return "Delivery: " + n.peers + " peer" + (n.peers === 1 ? "" : "s") + (n.adopted ? " (shared node)" : "")
    }
    function nodeColor() {
        var n = root.node || {}
        if (!root.coreSeen || n.error) return root.cBad
        if (!n.ready) return root.cWarn
        return n.peers > 0 ? root.cOk : root.cWarn
    }
    function copy(text) { clip.text = text; clip.selectAll(); clip.copy(); root.toast("Copied", false) }
    TextEdit { id: clip; visible: false }

    // ── reusable pieces
    component Label2: Text { color: root.cSub; font.pixelSize: 12; textFormat: Text.PlainText }
    component Value: Text { color: root.cText; font.pixelSize: 14; textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere }
    component Btn: LogosButton { Layout.preferredHeight: 32; Layout.preferredWidth: 96 }
    component Card: Rectangle {
        color: root.cSurface; radius: 10; border.color: root.cLine; border.width: 1
        Layout.fillWidth: true
    }
    component Field: TextField {
        color: root.cText; font.pixelSize: 13; selectByMouse: true
        placeholderTextColor: root.cFaint
        background: Rectangle { color: root.cRaised; radius: 6; border.color: parent.activeFocus ? root.cAccent : root.cLine }
    }

    Rectangle { anchors.fill: parent; color: root.cBg }

    ScrollView {
        id: scroll
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: scroll.availableWidth
            spacing: 14

            Item { Layout.preferredHeight: 4 }

            // Header
            RowLayout {
                Layout.leftMargin: 20; Layout.rightMargin: 20
                spacing: 12
                ColumnLayout {
                    spacing: 2
                    Text { text: "drand"; color: root.cText; font.pixelSize: 24; font.bold: true; textFormat: Text.PlainText }
                    Text {
                        text: "Public randomness and timelock rounds from the League of Entropy, carried over Logos Delivery"
                        color: root.cSub; font.pixelSize: 13; textFormat: Text.PlainText
                        Layout.fillWidth: true; wrapMode: Text.WordWrap
                    }
                }
                Item { Layout.fillWidth: true }
                Rectangle {
                    radius: 14; color: root.cRaised; border.color: root.cLine
                    implicitHeight: 28; implicitWidth: nodeText.implicitWidth + 34
                    Rectangle { width: 9; height: 9; radius: 5; color: root.nodeColor(); anchors.left: parent.left; anchors.leftMargin: 12; anchors.verticalCenter: parent.verticalCenter }
                    Text { id: nodeText; text: root.nodeLine(); color: root.cText; font.pixelSize: 12; textFormat: Text.PlainText
                           anchors.left: parent.left; anchors.leftMargin: 27; anchors.verticalCenter: parent.verticalCenter }
                }
            }

            // Latest round
            Card {
                Layout.leftMargin: 20; Layout.rightMargin: 20
                implicitHeight: latestCol.implicitHeight + 32
                ColumnLayout {
                    id: latestCol
                    anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16
                    spacing: 8
                    RowLayout {
                        spacing: 10
                        Label2 { text: "LATEST ROUND" }
                        Rectangle {
                            visible: !!root.latest
                            radius: 9; color: Qt.rgba(root.cOk.r, root.cOk.g, root.cOk.b, 0.15)
                            implicitHeight: 20; implicitWidth: okText.implicitWidth + 16
                            Text { id: okText; anchors.centerIn: parent; text: "✓ BLS-verified"; color: root.cOk; font.pixelSize: 11; textFormat: Text.PlainText }
                        }
                        Item { Layout.fillWidth: true }
                        Btn { Layout.preferredWidth: 120; text: "Fetch latest"; enabled: !root.acting.fetchLatest; onClicked: root.act("fetchLatest", [], "Fetching the latest round") }
                    }
                    Text {
                        text: root.latest ? "#" + root.latest.round : "No round yet"
                        color: root.cText; font.pixelSize: 34; font.bold: true; font.family: root.mono; textFormat: Text.PlainText
                    }
                    Label2 {
                        visible: !!root.latest
                        text: root.latest ? root.stamp(root.latest.time) + "  ·  " + root.ago(root.latest.time) + "  ·  via " + root.srcLabel(root.latest.source) : ""
                    }
                    Label2 { text: "Randomness (sha256 of the signature)"; visible: !!root.latest; Layout.topMargin: 6 }
                    RowLayout {
                        visible: !!root.latest
                        Layout.fillWidth: true
                        Value { text: root.latest ? root.latest.randomness : ""; font.family: root.mono; font.pixelSize: 13; Layout.fillWidth: true }
                        Btn { Layout.preferredWidth: 72; text: "Copy"; onClicked: root.copy(root.latest.randomness) }
                    }
                    Label2 { text: "Signature"; visible: !!root.latest }
                    RowLayout {
                        visible: !!root.latest
                        Layout.fillWidth: true
                        Value { text: root.latest ? root.latest.sig : ""; font.family: root.mono; font.pixelSize: 12; color: root.cSub; Layout.fillWidth: true }
                        Btn { Layout.preferredWidth: 72; text: "Copy"; onClicked: root.copy(root.latest.sig) }
                    }
                    Label2 {
                        text: "Current quicknet round: #" + Math.floor((root.nowSecs - (root.chain.genesis || 1692803367)) / (root.chain.period || 3) + 1)
                              + "  ·  a new round every " + (root.chain.period || 3) + " s"
                        color: root.cFaint
                    }
                }
            }

            RowLayout {
                Layout.leftMargin: 20; Layout.rightMargin: 20
                spacing: 14

                // Recent rounds
                Card {
                    Layout.alignment: Qt.AlignTop
                    Layout.preferredWidth: 1
                    implicitHeight: recentCol.implicitHeight + 32
                    ColumnLayout {
                        id: recentCol
                        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16
                        spacing: 6
                        Label2 { text: "RECENT ROUNDS (" + root.held + " held)" }
                        Label2 { visible: root.recent.length === 0; text: "Rounds appear here as they arrive over Delivery."; color: root.cFaint }
                        Repeater {
                            model: root.recent
                            delegate: RowLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: 10
                                Text { text: "#" + modelData.round; color: root.cText; font.family: root.mono; font.pixelSize: 13; textFormat: Text.PlainText; Layout.preferredWidth: 100 }
                                Text { text: root.shortHex(modelData.randomness); color: root.cSub; font.family: root.mono; font.pixelSize: 12; textFormat: Text.PlainText; Layout.fillWidth: true; elide: Text.ElideRight }
                                Text { text: root.srcLabel(modelData.source); color: modelData.source === "delivery" ? root.cOk : root.cFaint; font.pixelSize: 11; textFormat: Text.PlainText }
                            }
                        }
                    }
                }

                // Relay
                Card {
                    Layout.alignment: Qt.AlignTop
                    Layout.preferredWidth: 1
                    implicitHeight: relayCol.implicitHeight + 32
                    ColumnLayout {
                        id: relayCol
                        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16
                        spacing: 8
                        RowLayout {
                            Label2 { text: "RELAY" }
                            Item { Layout.fillWidth: true }
                            Btn {
                                Layout.preferredWidth: 130
                                text: root.relay.enabled ? "Stop relaying" : "Start relaying"
                                enabled: !root.acting.setRelay
                                onClicked: root.act("setRelay", [root.relay.enabled ? "false" : "true"],
                                                    root.relay.enabled ? "Relay stopped" : "Relay started")
                            }
                        }
                        Value {
                            Layout.fillWidth: true
                            text: root.relay.enabled
                                  ? "Publishing every " + root.ordinal(root.relay.step) + " from drand to " + root.topic + "."
                                  : "Off. When on, this node fetches rounds from drand over HTTPS, verifies them, and publishes them on " + root.topic + " for other Logos apps."
                            color: root.relay.enabled ? root.cText : root.cSub; font.pixelSize: 13; wrapMode: Text.WordWrap
                        }
                        GridLayout {
                            visible: !!root.relay.enabled || (root.relay.sent || 0) > 0
                            columns: 2; columnSpacing: 14; rowSpacing: 4
                            Label2 { text: "Sent" }               Value { text: String(root.relay.sent || 0) }
                            Label2 { text: "Failed / skipped" }   Value { text: (root.relay.failed || 0) + " / " + (root.relay.skipped || 0) }
                            Label2 { text: "In the last 10 min" } Value { text: (root.relay.sentInWindow || 0) + " of " + (root.relay.maxPerWindow || 0) + " allowed" }
                            Label2 { text: "Last round sent" }     Value { text: root.relay.lastRound ? "#" + root.relay.lastRound : "-" }
                            Label2 { text: "Next round" }          Value { text: root.relay.nextRound ? "#" + root.relay.nextRound : "-" }
                        }
                        Value { visible: !!root.relay.lastError; text: root.relay.lastError || ""; color: root.cBad; font.pixelSize: 12; Layout.fillWidth: true }
                        RowLayout {
                            spacing: 6
                            Label2 { text: "Every" }
                            Field { id: stepField; implicitWidth: 48; text: String(root.relay.step || 3); validator: IntValidator { bottom: 1; top: 1200 } }
                            Label2 { text: "rounds, at most" }
                            Field { id: capField; implicitWidth: 56; text: String(root.relay.maxPerWindow || 75); validator: IntValidator { bottom: 1; top: 100000 } }
                            Label2 { text: "per 10 min" }
                            Btn {
                                Layout.preferredWidth: 64
                                text: "Save"
                                enabled: !root.acting.setConfig
                                onClicked: root.act("setConfig", [JSON.stringify({ step: parseInt(stepField.text), maxPerWindow: parseInt(capField.text) })], "Relay settings saved")
                            }
                        }
                        Label2 {
                            Layout.fillWidth: true; wrapMode: Text.WordWrap; color: root.cFaint
                            text: "Under RLN a node may publish about 100 messages per 10 minutes, shared by all apps on it. Every 3rd round is about 67."
                        }
                    }
                }
            }

            // ── Timelock demo: seal a message to a future round, watch it open
            RowLayout {
                Layout.leftMargin: 20; Layout.rightMargin: 20
                spacing: 14

                Card {
                    Layout.alignment: Qt.AlignTop
                    Layout.preferredWidth: 1
                    implicitHeight: sealCol.implicitHeight + 32
                    ColumnLayout {
                        id: sealCol
                        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16
                        spacing: 8
                        Label2 { text: "TIMELOCK: SEAL A MESSAGE" }
                        Value {
                            Layout.fillWidth: true; color: root.cSub; font.pixelSize: 12; wrapMode: Text.WordWrap
                            text: "Sealed to a future round, the message opens when that round is published - for anyone holding it, and for nobody before, not even you."
                        }
                        Rectangle {
                            Layout.fillWidth: true; Layout.preferredHeight: 84
                            color: root.cRaised; radius: 6; border.color: sealText.activeFocus ? root.cAccent : root.cLine
                            ScrollView {
                                anchors.fill: parent; anchors.margins: 6
                                TextArea {
                                    id: sealText
                                    color: root.cText; font.pixelSize: 13; wrapMode: TextEdit.Wrap; selectByMouse: true
                                    placeholderText: "A message for the future…"; placeholderTextColor: root.cFaint
                                    background: null
                                }
                            }
                        }
                        RowLayout {
                            spacing: 6
                            Label2 { text: "Opens in" }
                            Field { id: sealMins; implicitWidth: 56; text: "1"; validator: DoubleValidator { bottom: 0 } }
                            Label2 { text: "min" }
                            Item { Layout.fillWidth: true }
                            Btn {
                                Layout.preferredWidth: 90
                                text: root.acting.seal ? "Sealing…" : "Seal"
                                enabled: sealText.text.length > 0 && !root.acting.seal
                                onClicked: root.sealNow(sealText.text, parseFloat(sealMins.text || "0"), function () { sealText.text = "" })
                            }
                        }
                        Label2 {
                            Layout.fillWidth: true; wrapMode: Text.WordWrap; color: root.cFaint
                            text: "Uses drand's tlock format (an age file): drand's tle tool, tlock-rs and tlock-js open it too."
                        }
                    }
                }

                Card {
                    Layout.alignment: Qt.AlignTop
                    Layout.preferredWidth: 1
                    implicitHeight: openCol.implicitHeight + 32
                    ColumnLayout {
                        id: openCol
                        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16
                        spacing: 8
                        property var result: null
                        Label2 { text: "OPEN A TLOCK CIPHERTEXT" }
                        Rectangle {
                            Layout.fillWidth: true; Layout.preferredHeight: 112
                            color: root.cRaised; radius: 6; border.color: openText.activeFocus ? root.cAccent : root.cLine
                            ScrollView {
                                anchors.fill: parent; anchors.margins: 6
                                TextArea {
                                    id: openText
                                    color: root.cText; font.pixelSize: 11; font.family: root.mono; wrapMode: TextEdit.WrapAnywhere; selectByMouse: true
                                    placeholderText: "-----BEGIN AGE ENCRYPTED FILE-----\n…"; placeholderTextColor: root.cFaint
                                    background: null
                                }
                            }
                        }
                        RowLayout {
                            Btn {
                                text: "Open"
                                enabled: openText.text.length > 0
                                onClicked: root.openCipher(openText.text, function (o) { openCol.result = o })
                            }
                            Btn {
                                Layout.preferredWidth: 80
                                text: "Clear"
                                onClicked: { openText.text = ""; openCol.result = null }
                            }
                        }
                        Value {
                            visible: !!openCol.result
                            Layout.fillWidth: true; font.pixelSize: 13; wrapMode: Text.Wrap
                            color: !openCol.result ? root.cText : openCol.result.ok ? root.cText : openCol.result.locked ? root.cWarn : root.cBad
                            text: !openCol.result ? ""
                                  : openCol.result.ok ? openCol.result.plaintext
                                  : openCol.result.locked ? "🔒 Locked until round #" + openCol.result.round + ": " + root.stamp(openCol.result.time) + " (" + root.until(openCol.result.time) + ")"
                                  : openCol.result.pending ? "Fetching round #" + openCol.result.round + "…"
                                  : (openCol.result.error || "Could not open it")
                        }
                    }
                }
            }

            // Sealed messages, newest first; each opens by itself when its round is out. The user's
            // own (sealed here) first; what other modules sealed through drand_core (e.g. a game's
            // timelocked keys) in a second, folded section.
            Repeater {
              model: [{ mine: true, title: "YOUR SEALED MESSAGES" }, { mine: false, title: "SEALED BY OTHER APPS" }]
              delegate: Card {
                id: sealedCard
                required property var modelData
                readonly property var items: root.sealed.filter(function (x) { return !!x.mine === sealedCard.modelData.mine })
                property bool shown: modelData.mine
                Layout.leftMargin: 20; Layout.rightMargin: 20
                visible: items.length > 0
                implicitHeight: sealedCol.implicitHeight + 32
                ColumnLayout {
                    id: sealedCol
                    anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16
                    spacing: 10
                    RowLayout {
                        Label2 { text: sealedCard.modelData.title + " (" + sealedCard.items.length + ")" }
                        Item { Layout.fillWidth: true }
                        Btn { visible: !sealedCard.modelData.mine; Layout.preferredWidth: 90; text: sealedCard.shown ? "Hide" : "Show"; onClicked: sealedCard.shown = !sealedCard.shown }
                        Btn { Layout.preferredWidth: 90; text: "Forget all"; onClicked: root.act("forgetSealed", [sealedCard.modelData.mine ? "mine" : "others"], "Sealed messages forgotten") }
                    }
                    Text {
                        visible: !sealedCard.modelData.mine && sealedCard.shown
                        Layout.fillWidth: true; wrapMode: Text.Wrap; color: root.cSub; font.pixelSize: 12; textFormat: Text.PlainText
                        text: "Sealed through drand_core by other modules (for example a game's timelocked orders). They open here too once their round is out."
                    }
                    Repeater {
                        model: sealedCard.shown ? sealedCard.items : []
                        delegate: Rectangle {
                            id: sealedItem
                            required property var modelData
                            Layout.fillWidth: true
                            radius: 8; color: root.cRaised; border.color: root.cLine
                            implicitHeight: itemCol.implicitHeight + 20
                            readonly property bool due: modelData.time <= root.nowSecs
                            readonly property var plain: root.openedById[modelData.id]
                            readonly property bool isOpen: plain !== undefined
                            ColumnLayout {
                                id: itemCol
                                anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 10
                                spacing: 6
                                RowLayout {
                                    spacing: 10
                                    Text { text: sealedItem.isOpen ? "🔓" : "🔒"; font.pixelSize: 16; textFormat: Text.PlainText }
                                    Text {
                                        text: "Round #" + sealedItem.modelData.round; color: root.cText; font.family: root.mono; font.pixelSize: 13; textFormat: Text.PlainText
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: sealedItem.isOpen ? "opened · round published " + root.ago(sealedItem.modelData.time)
                                              : sealedItem.due ? "round published - opening…"
                                              : "opens " + root.until(sealedItem.modelData.time) + " (" + root.stamp(sealedItem.modelData.time) + ")"
                                        color: sealedItem.isOpen ? root.cOk : sealedItem.due ? root.cWarn : root.cSub
                                        font.pixelSize: 12; textFormat: Text.PlainText; elide: Text.ElideRight
                                    }
                                    Btn { Layout.preferredWidth: 120; text: "Copy ciphertext"; onClicked: root.copy(sealedItem.modelData.ciphertext) }
                                    Btn { Layout.preferredWidth: 72; text: "Forget"; onClicked: root.act("forgetSealed", [sealedItem.modelData.id], "") }
                                }
                                Value {
                                    Layout.fillWidth: true
                                    visible: sealedItem.isOpen
                                    text: sealedItem.isOpen ? sealedItem.plain : ""
                                    wrapMode: Text.Wrap
                                }
                                Value {
                                    Layout.fillWidth: true
                                    visible: !sealedItem.isOpen
                                    text: sealedItem.modelData.ciphertext.split("\n").slice(1, 3).join("") + "…"
                                    color: root.cFaint; font.family: root.mono; font.pixelSize: 11; elide: Text.ElideRight; wrapMode: Text.NoWrap
                                }
                            }
                        }
                    }
                }
              }
            }

            RowLayout {
                Layout.leftMargin: 20; Layout.rightMargin: 20
                spacing: 14

                // Verify tool
                Card {
                    Layout.alignment: Qt.AlignTop
                    Layout.preferredWidth: 1
                    implicitHeight: vCol.implicitHeight + 32
                    ColumnLayout {
                        id: vCol
                        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16
                        spacing: 8
                        property var result: null
                        Label2 { text: "VERIFY A ROUND" }
                        Field { id: vRound; Layout.fillWidth: true; placeholderText: "Round number"; validator: RegularExpressionValidator { regularExpression: /[0-9]{0,19}/ } }
                        Field { id: vSig; Layout.fillWidth: true; placeholderText: "Signature (96 hex characters)"; font.family: root.mono }
                        RowLayout {
                            Btn {
                                text: "Verify"
                                enabled: vRound.text.length > 0 && vSig.text.length > 0
                                onClicked: root.core("verify", [vRound.text.trim(), vSig.text.trim()], function (raw) {
                                    var o = root.parse(raw)
                                    if (!o) { root.toast("No answer from drand_core", true); return }
                                    vCol.result = o
                                })
                            }
                            Btn {
                                Layout.preferredWidth: 110
                                text: "Use latest"
                                enabled: !!root.latest
                                onClicked: { vRound.text = String(root.latest.round); vSig.text = root.latest.sig }
                            }
                        }
                        Value {
                            visible: !!vCol.result
                            Layout.fillWidth: true; font.pixelSize: 13; wrapMode: Text.WordWrap
                            color: vCol.result && vCol.result.valid ? root.cOk : root.cBad
                            text: !vCol.result ? "" : vCol.result.valid ? "✓ Valid quicknet round. Randomness " + root.shortHex(vCol.result.randomness)
                                                                       : "✗ " + (vCol.result.error || "Not valid")
                        }
                    }
                }
            }

            // About + diagnostics
            Card {
                Layout.leftMargin: 20; Layout.rightMargin: 20
                implicitHeight: aboutCol.implicitHeight + 32
                ColumnLayout {
                    id: aboutCol
                    anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16
                    spacing: 6
                    RowLayout {
                        Label2 { text: "ABOUT" }
                        Item { Layout.fillWidth: true }
                        Btn {
                            Layout.preferredWidth: 150
                            text: "Copy diagnostics"
                            onClicked: root.copy(JSON.stringify({ view: root.viewVersion, core: root.version, topic: root.topic, node: root.node,
                                                                  counters: root.counters, relay: root.relay, latest: root.latest ? root.latest.round : null }, null, 1))
                        }
                    }
                    Value {
                        Layout.fillWidth: true; color: root.cSub; font.pixelSize: 12; wrapMode: Text.WordWrap
                        text: "Rounds come from drand's quicknet (" + root.shortHex(root.chain.hash) + "), signed by the League of Entropy's threshold key. "
                              + "Every round is checked against quicknet's public key before it is shown, so a relay can't forge one. "
                              + "Received " + (root.counters.received || 0) + ", verified " + (root.counters.verified || 0)
                              + ", rejected " + (root.counters.rejected || 0) + ".  drand_core " + root.version + " · view " + root.viewVersion
                    }
                }
            }

            Item { Layout.preferredHeight: 16 }
        }
    }

    // Toast
    Rectangle {
        visible: root.toastText !== ""
        anchors.bottom: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter; anchors.bottomMargin: 20
        radius: 8; color: root.toastBad ? root.cBad : root.cRaised; border.color: root.cLine
        implicitWidth: toastLabel.implicitWidth + 28; implicitHeight: toastLabel.implicitHeight + 16
        Text { id: toastLabel; anchors.centerIn: parent; text: root.toastText; color: root.toastBad ? "white" : root.cText; font.pixelSize: 13; textFormat: Text.PlainText }
    }
}
