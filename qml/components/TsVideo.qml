import QtQuick
import QtMultimedia

VideoOutput {
    id: screen
    objectName: "televisionVideo"
    property url file
    readonly property alias playerState: player.playbackState
    readonly property alias errorText: player.errorString
    readonly property bool hasVideo: player.hasVideo
    readonly property var position: player.position
    function play() { player.play() }
    function stop() { player.stop() }
    fillMode: VideoOutput.PreserveAspectFit
    MediaPlayer {
        id: player
        source: screen.file
        videoOutput: screen
        audioOutput: AudioOutput { volume: 0.6 }
    }
}
