import QtQuick
Window { id: w; width: 640; height: 480; visible: true; color: "#203040"
  Rectangle { x: 20; y: 20; width: 180; height: 100; radius: 18; border { color: "gold"; width: 3 }
    gradient: Gradient { GradientStop { position: 0; color: "#c04040" } GradientStop { position: 1; color: "#4040c0" } } }
  Text { x: 220; y: 20; text: "WebGPU under Qt Quick"; color: "white"; font.pixelSize: 30 }
  Text { x: 220; y: 64; text: "Native text 0123456789"; color: "#80ff80"; font.pixelSize: 14; renderType: Text.NativeRendering }
  Text { x: 220; y: 88; text: "Outline"; color: "yellow"; style: Text.Outline; styleColor: "black"; font.pixelSize: 24 }
  Image { x: 20; y: 140; width: 160; height: 160; source: "image://test/a"; smooth: false }
  Image { x: 200; y: 140; width: 160; height: 160; source: "image://test/a"; smooth: true }
  Image { x: 380; y: 140; width: 20; height: 20; source: "image://test/b"; smooth: true; mipmap: true }
  Item { x: 380; y: 170; width: 100; height: 100; clip: true; Rectangle { x: 40; y: 40; width: 100; height: 100; color: "orange"; rotation: 20 } }
  Item { x: 510; y: 170; width: 90; height: 90; clip: true; rotation: 30; Image { width: 160; height: 160; source: "image://test/a" } }
  Item { x: 20; y: 320; width: 200; height: 120; opacity: 0.5; layer.enabled: true
    Rectangle { width: 120; height: 80; color: "red" } Rectangle { x: 60; y: 30; width: 120; height: 80; color: "lime" } }
  Item { x: 240; y: 320; width: 160; height: 120; layer.enabled: true; layer.samples: 4
    Rectangle { anchors.centerIn: parent; width: 90; height: 90; rotation: 33; color: "cyan" } }
  Repeater { model: 300; Rectangle { required property int index; x: 420 + (index % 20) * 10; y: 320 + Math.floor(index / 20) * 10; width: 8; height: 8; color: Qt.hsla(index / 300, .8, .5, 1) } }
}
