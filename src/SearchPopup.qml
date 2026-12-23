import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Finds a security by code, name or pinyin initials, and adds it to the watchlist.
Popup {
    id: popup
    required property bool rightToLeft
    required property color faint
    required property color highlight
    required property color paper
    required property color ink
    required property var tags

    // Until the lookup answers, the list may not hold what was typed yet, so
    // Enter then means the text, unless the user has picked a row.
    property bool moved: false

    function accept() {
        const found = backend.searchCandidates
        if (found.length > 0 && (moved || backend.searchHint === ""))
            backend.addAndSelectSymbol(found[Math.max(0, results.currentIndex)].symbol)
        else
            backend.addAndSelectSymbol(field.text)
    }

    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: Math.round(parent.height * 0.14)
    width: Math.min(440, parent.width - 32)
    modal: true
    focus: true
    padding: 0
    // Material dims a dark window with a light gray.
    Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.45) }

    background: Rectangle {
        color: popup.paper
        border.color: popup.highlight
        radius: theme.radius
    }

    onAboutToShow: field.clear()
    onOpened: { backend.openSearch(); field.forceActiveFocus() }
    onClosed: backend.closeSearch()

    Connections {
        target: backend
        function onSymbolAdded() { popup.close() }
        function onSearchChanged() {
            popup.moved = false
            results.currentIndex = 0
        }
    }

    contentItem: ColumnLayout {
        spacing: 0
        LayoutMirroring.enabled: popup.rightToLeft
        LayoutMirroring.childrenInherit: true

        TextInput {
            id: field
            objectName: "searchField"
            Layout.fillWidth: true
            Layout.margins: 16
            color: popup.ink
            selectionColor: theme.accent
            selectedTextColor: theme.accentForeground
            font.pixelSize: theme.textSize + 4
            horizontalAlignment: TextInput.AlignLeft
            clip: true
            maximumLength: 40
            Accessible.name: placeholder.text

            onTextChanged: if (popup.visible) backend.querySymbolInput(text)
            onAccepted: popup.accept()
            Keys.onUpPressed: { popup.moved = true; results.decrementCurrentIndex() }
            Keys.onDownPressed: { popup.moved = true; results.incrementCurrentIndex() }

            Label {
                id: placeholder
                anchors.fill: parent
                visible: field.text === "" && field.preeditText === ""
                text: qsTr("Code, name or pinyin initials")
                color: popup.faint
                font: field.font
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignLeft
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: popup.highlight
        }

        ListView {
            id: results
            objectName: "searchResults"
            Layout.fillWidth: true
            Layout.margins: 6
            Layout.preferredHeight: Math.min(contentHeight, 6 * (theme.textSize + 24))
            visible: count > 0
            clip: true
            model: backend.searchCandidates

            delegate: Rectangle {
                id: result
                required property int index
                required property var modelData
                width: ListView.view.width
                height: theme.textSize + 24
                radius: Math.min(4, theme.radius)
                color: ListView.isCurrentItem ? popup.highlight : "transparent"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 10

                    Label {
                        Layout.preferredWidth: theme.textSize * 2
                        text: popup.tags(result.modelData.symbol)
                        color: popup.faint
                        font.pixelSize: theme.textSize - 2
                        font.bold: true
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        text: result.modelData.symbol.replace(/\.[A-Z]+$/, "")
                        font.pixelSize: theme.textSize + 1
                        font.features: ({ "tnum": 1 })
                    }
                    Label {
                        Layout.fillWidth: true
                        text: result.modelData.name
                        color: popup.faint
                        elide: Text.ElideRight
                        font.pixelSize: theme.textSize + 1
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        text: [result.modelData.isIndex ? qsTr("Index") : "",
                               result.modelData.listed ? qsTr("In the list") : ""].filter(t => t !== "").join(" · ")
                        color: popup.faint
                        font.pixelSize: theme.textSize - 1
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: backend.addAndSelectSymbol(result.modelData.symbol)
                }
            }
        }

        Label {
            objectName: "searchHint"
            Layout.fillWidth: true
            Layout.margins: 16
            Layout.topMargin: results.visible ? 4 : 16
            visible: text !== ""
            text: backend.searchHint !== "" ? backend.searchHint
                : field.text === "" ? qsTr("Try 700, 600519 or AAPL") : ""
            color: popup.faint
            wrapMode: Text.Wrap
            font.pixelSize: theme.textSize
            horizontalAlignment: Text.AlignLeft
        }
    }
}
