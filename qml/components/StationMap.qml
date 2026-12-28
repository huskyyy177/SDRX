import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: chart
    objectName: "stationMap"
    property bool docked: false
    property bool explorer:false
    property bool footprint:true
    property var propagation:[]
    onPropagationChanged:repaint()
    onFootprintChanged:repaint()
    signal markerPicked(var marker)
    property Flickable scrollViewport
    signal exampleRequested()
    property double exampleEpoch: 0
    readonly property string exampleDate: exampleEpoch ? new Date(exampleEpoch).toISOString().slice(0,16).replace("T"," ")+" UTC" : ""
    onExampleEpochChanged:if (earth) earth.refreshSun(exampleEpoch)
    property bool skyMode: false
    property var skyObjects: []
    property bool globe: false
    property real longitude: 0
    property real latitude: 0
    property real zoom: 1
    property var markers: []
    readonly property bool layerLoading: earth.loading
    signal layerReady(string error)
    Connections { target: earth; function onLayerReady(error) { chart.layerReady(error) } }
    function cancelLoad() { earth.cancelLoad() }
    function loadCloud(file, west, south, east, north) { earth.requestCloud(file, west, south, east, north); return "" }
    function loadAptFile(file,tle,utc,channel) { earth.requestAptFile(file,tle,utc,channel); return "" }
    function loadAptScan(image,tle,utc,channel) { earth.requestAptScan(image,tle,utc,channel); return "" }
    function loadBeacons(file) { earth.requestBeacons(file); return "" }
    readonly property bool hasTiles: earth.tileCredit.length>0
    readonly property real maxZoom: hasTiles || earth.streets ? 4194304 : 256
    readonly property real minZoom: globe ? .10 : 1
    function openTiles(url) {
        const err=earth.openTiles(url)
        if (!err && earth.tileCenter.length===3) {
            const focus=earth.tileCenter
            zoom=Math.max(1,Math.min(maxZoom,256*Math.pow(2,focus[2])/(globe ? Math.PI*Math.min(earth.width,earth.height)*.84*Math.max(.02,Math.cos(focus[1]*Math.PI/180)) : earth.width)))
            setCenter(focus[0],focus[1])
        }
        return err
    }
    function clearTiles() { earth.clearTiles(); zoom=Math.min(zoom,maxZoom); setCenter(longitude,latitude) }
    function clearCloud() { earth.clearCloud() }
    readonly property bool hasCloud: earth.cloudLoaded
    readonly property var details: selected && app.targetDetails.id===String(selected.id).toUpperCase() && app.targetDetails.call===String(selected.call||"").trim().toUpperCase() ? app.targetDetails : ({})
    property var track: []
    property var delayCurves: []
    onDelayCurvesChanged: repaint()
    property bool trails: true
    property var hiddenKinds: []
    property string selectedUid: ""
    property bool following: false
    property bool showLabels: true
    property bool showPlaces: true
    property bool showGrid: false
    property bool showRoads: true
    property bool showPassPlot: true
    property var passForecast: ({})
    property bool useRelief: true
    property bool sunlight: false
    property bool searching: false
    property var searchPin: null
    property int suggestion: 0
    readonly property var results: searching ? lookup(searchField.text, shown) : []
    function heightKm(m) {
        if (m.altKm !== undefined && isFinite(m.altKm)) return m.altKm
        return m.altFt !== undefined && isFinite(m.altFt) ? m.altFt * .0003048 : 0
    }
    function locate(m) { return earth.projectAtAltitude(m.lon, m.lat, heightKm(m)) }
    function focusFix(m) {
        following=false
        if (!globe && Math.abs(m.lat)>85.05112878) changeProjection(1)
        selectedUid=m.uid
        const scale=m.kind === "sat" && globe ? .84 : m.kind === "place" ? 24 : 12
        zoom=Math.max(zoom,scale)
        setCenter(m.lon,m.lat)
    }
    function lookup(input, rows) {
        const text=input.trim(), key=text.toLowerCase()
        if (!text) return []
        const results=[]
        const pair=text.match(/^([+-]?(?:\d+(?:\.\d*)?|\.\d+))\s*[,， ]\s*([+-]?(?:\d+(?:\.\d*)?|\.\d+))$/)
        if (pair && Math.abs(Number(pair[1]))<=90 && Math.abs(Number(pair[2]))<=180)
            results.push({id:text, lat:Number(pair[1]), lon:Number(pair[2]), source:qsTranslate("SDRX", "坐标")})
        for (const m of rows) {
            if (m.kind!=="place" && [m.id,m.call].some(v => v && String(v).toLowerCase().includes(key))) results.push(m)
            if (results.length>=6) return results
        }
        for (const place of earth.findPlaces(text)) {
            results.push({id:place.name,lat:place.lat,lon:place.lon,source:qsTranslate("SDRX", "地名")})
            if (results.length>=6) break
        }
        return results
    }
    function chooseResult(row) {
        if (!row) return
        searching=false; searchField.text=""; searchField.focus=false
        if (row.uid) { focusFix(row); return }
        searchPin={uid:"search/pin",kind:"place",id:row.id,lat:row.lat,lon:row.lon,source:row.source}
        focusFix(searchPin)
    }
    function layerName(m) {
        const layer=layers.find(l=>l.key===m.kind)
        return layer ? layer.label : (m.source || m.kind)
    }
    readonly property var layers: [
        {key:"adsb", label:qsTranslate("SDRX", "飞机"), color:"#ffce75"}, {key:"ais", label:qsTranslate("SDRX", "船舶"), color:"#6ed4fc"},
        {key:"ax25", label:"APRS", color:"#8fe1a1"}, {key:"rs41", label:qsTranslate("SDRX", "探空"), color:"#efabdc"}, {key:"droneburst", label:qsTranslate("SDRX", "无人机"), color:"#f5ad89"},
        {key:"vor", label:"VOR", color:"#d4b8ff"}, {key:"sat", label:qsTranslate("SDRX", "卫星"), color:"#ff9573"},
        {key:"airport",label:"机场",color:"#86ddff"},
        {key:"port",label:"港口",color:"#54d6e9"},{key:"route",label:"航道",color:"#fd9e67"},
        {key:"station",label:"电台",color:"#f1d777"},{key:"sample",label:"场强",color:"#abdf8c"},
        {key:"beacon", label:qsTranslate("SDRX", "信标"), color:"#eff080"},
        {key:"tdoa", label:qsTranslate("SDRX", "时差交点"), color:"#54d6e9"}, {key:"site", label:qsTranslate("SDRX", "观测站"), color:"#e3edf5"}]
    readonly property var shown: markers.concat(earth.beacons,searchPin ? [searchPin] : []).filter(m => m && isFinite(m.lat) && isFinite(m.lon) && Math.abs(m.lat)<=90 && Math.abs(m.lon)<=180 && !hiddenKinds.includes(m.kind))
    readonly property var selected: shown.find(m => m.uid === selectedUid) || null
    onShownChanged: { if (!shown.some(m => m.uid === selectedUid)) selectedUid=""; repaint() }
    onTrackChanged: repaint()
    onTrailsChanged: repaint()
    onSelectedUidChanged: { if (!selectedUid) following=false; repaint() }
    onSelectedChanged: if (following && selected) setCenter(selected.lon,selected.lat)
    onFollowingChanged: if (following && selected) setCenter(selected.lon,selected.lat)
    onShowLabelsChanged: repaint()
    onVisibleChanged: if (visible) repaint()
    spacing: 4
    function repaint() { if (overlay && overlay.available && visible) overlay.requestPaint() }
    function wrap(lon) { return lon-360*Math.floor((lon+180)/360) }
    function setCenter(lon,lat) {
        longitude=wrap(lon)
        latitude=globe ? Math.max(-90,Math.min(90,lat)) : earth.flatCenterFor(lon,lat,earth.width/2,earth.height/2,zoom).y
    }
    function magnify(factor, x, y) {
        const next=Math.max(minZoom,Math.min(maxZoom,zoom*factor))
        if (next===zoom) return
        if (!globe && !following) {
            const anchor=earth.coordinateAt(x,y)
            const center=earth.flatCenterFor(anchor.x,anchor.y,x,y,next)
            zoom=next; setCenter(center.x,center.y)
        } else { zoom=next; setCenter(longitude,latitude) }
    }
    function changeProjection(i) {
        skyMode=i===2; globe=i===1; zoom=Math.max(minZoom,zoom)
        setCenter(longitude,latitude); repaint()
    }
    function toggleLayer(key) {
        hiddenKinds=hiddenKinds.includes(key) ? hiddenKinds.filter(k=>k!==key) : hiddenKinds.concat([key])
    }
    function radialFrom(beacon) {
        const path=[beacon], rad=Math.PI/180, lat=beacon.lat*rad, bearing=beacon.bearing*rad
        for (let km=10; km<=120; km+=10) {
            const arc=km/6371, next=Math.asin(Math.sin(lat)*Math.cos(arc)+Math.cos(lat)*Math.sin(arc)*Math.cos(bearing))
            const delta=Math.atan2(Math.sin(bearing)*Math.sin(arc)*Math.cos(lat),Math.cos(arc)-Math.sin(lat)*Math.sin(next))
            path.push({lat:next/rad,lon:wrap(beacon.lon+delta/rad)})
        }
        return path
    }
    // Initial great-circle bearing and surface range from the configured site.
    function rangeFromSite(m) {
        const site = markers.find(row => row.uid === "observer")
        if (!site || !m || m.uid === site.uid) return ""
        const rad = Math.PI / 180, a = site.lat * rad, b = m.lat * rad, d = wrap(m.lon-site.lon) * rad
        const y = Math.sin(d)*Math.cos(b), x = Math.cos(a)*Math.sin(b)-Math.sin(a)*Math.cos(b)*Math.cos(d)
        const angle = Math.atan2(Math.hypot(x,y), Math.sin(a)*Math.sin(b)+Math.cos(a)*Math.cos(b)*Math.cos(d))
        const km = 6371.009 * angle
        if (km < .001) return qsTranslate("SDRX", "距观测站 0 km")
        const az = (Math.atan2(y,x)/rad+360)%360
        return qsTranslate("SDRX", "距观测站 ") + km.toFixed(km<100 ? 1 : 0) + qsTranslate("SDRX", " km  ·  方位 ") + az.toFixed(1) + "°"
    }
    function trafficText(m) {
        const result=[]
        if (m.altFt !== undefined) result.push(Math.round(m.altFt) + " ft")
        else if (m.altKm !== undefined) result.push(Number(m.altKm).toFixed(1) + " km")
        if (m.shipType !== undefined) result.push("船型 "+m.shipType)
        if (m.speedKt !== undefined) result.push(Number(m.speedKt).toFixed(1) + " kn")
        if (m.course !== undefined) result.push(qsTranslate("SDRX", "航迹 ") + Math.round(m.course) + "°")
        if (m.climbFpm !== undefined) result.push(Math.round(m.climbFpm) + " ft/min")
        return result.join("  ·  ")
    }
    function pick(x,y) {
        let nearest="", distance=15*Theme.uiScale
        for (const m of shown) {
            const p=locate(m), d=Math.hypot(p.x-x,p.y-y)
            if (p.z>=0 && d<=distance) { nearest=m.uid; distance=d }
        }
        if (nearest!==selectedUid) following=false
        selectedUid=nearest
        if(selected) markerPicked(selected)
    }
    RowLayout {
        Layout.fillWidth:true
        SegmentedControl {
            objectName:"stationProjection"; Layout.fillWidth:true
            model:[qsTranslate("SDRX", "2D 地图"),qsTranslate("SDRX", "3D 地球"),qsTranslate("SDRX", "天空")]
            currentIndex:chart.skyMode ? 2 : (chart.globe ? 1 : 0)
            onActivated: i=>chart.changeProjection(i)
        }
    }
    RowLayout {
        visible:!chart.skyMode; Layout.fillWidth:true; spacing:4
        InputField {
            id:searchField; objectName:"mapSearch"; Layout.fillWidth:true; Layout.minimumWidth:50
            placeholderText:qsTranslate("SDRX", "呼号、地名或纬度,经度"); Accessible.name:placeholderText
            onTextChanged:{ chart.searching=text.trim().length>0; chart.suggestion=0 }
            onAccepted:chart.chooseResult(chart.results[chart.suggestion])
            Keys.onDownPressed:chart.suggestion=Math.min(chart.results.length-1,chart.suggestion+1)
            Keys.onUpPressed:chart.suggestion=Math.max(0,chart.suggestion-1)
            Keys.onEscapePressed:{chart.searching=false; text=""; focus=false}
        }
        FlatButton { objectName:"mapFollow"; label:qsTranslate("SDRX", "跟随"); compact:true; enabled:!!chart.selected; checked:chart.following
            onClicked:chart.following=!chart.following }
        FlatButton { label:qsTranslate("SDRX", "图层"); compact:true; onClicked:layersMenu.open()
            Menu {
                id:layersMenu; y:parent.height; x:parent.width-width
                MenuItem { text:qsTranslate("SDRX", "街道地图（在线）"); checkable:true; checked:earth.streets
                    onTriggered:{ earth.streets=!earth.streets; chart.zoom=Math.min(chart.zoom,chart.maxZoom); chart.setCenter(chart.longitude,chart.latitude) } }
                MenuItem { text:qsTranslate("SDRX", "地形晕渲"); checkable:true; checked:chart.useRelief; onTriggered:chart.useRelief=!chart.useRelief }
                MenuItem { text:qsTranslate("SDRX", "公路、河流和边界"); checkable:true; checked:chart.showRoads; onTriggered:chart.showRoads=!chart.showRoads }
                MenuItem { text:qsTranslate("SDRX", "地名"); checkable:true; checked:chart.showPlaces; onTriggered:chart.showPlaces=!chart.showPlaces }
                MenuItem { text:qsTranslate("SDRX", "经纬网"); checkable:true; checked:chart.showGrid; onTriggered:chart.showGrid=!chart.showGrid }
                MenuItem { text:qsTranslate("SDRX", "过境方位与仰角"); enabled:chart.globe && !!chart.passForecast.passPath; checkable:true; checked:chart.showPassPlot; onTriggered:chart.showPassPlot=!chart.showPassPlot }
                MenuItem { text:qsTranslate("SDRX", "昼夜光照"); enabled:chart.globe; checkable:true; checked:chart.sunlight; onTriggered:chart.sunlight=!chart.sunlight }
                MenuSeparator {}
                MenuItem { text:qsTranslate("SDRX", "目标标签"); checkable:true; checked:chart.showLabels; onTriggered:chart.showLabels=!chart.showLabels }
                MenuItem { text:qsTranslate("SDRX", "轨迹"); checkable:true; checked:chart.trails; onTriggered:chart.trails=!chart.trails }
                Menu {
                    id:targetLayers; title:qsTranslate("SDRX", "目标类型")
                    Instantiator {
                        model:chart.layers
                        delegate: MenuItem { required property var modelData; text:modelData.label; checkable:true; checked:!chart.hiddenKinds.includes(modelData.key); onTriggered:chart.toggleLayer(modelData.key) }
                        onObjectAdded:(index,object)=>targetLayers.insertItem(index,object)
                        onObjectRemoved:(index,object)=>targetLayers.removeItem(object)
                    }
                }
                MenuItem { text:qsTranslate("SDRX", "云图"); enabled:earth.cloudLoaded; checkable:true; checked:earth.cloudVisible; onTriggered:earth.cloudVisible=!earth.cloudVisible }
                MenuItem { objectName:"mapOrbitExample"; text:chart.exampleDate ? qsTranslate("SDRX", "关闭历史轨道示例") : qsTranslate("SDRX", "历史轨道示例"); onTriggered:chart.exampleRequested() }
                MenuItem { text:qsTranslate("SDRX", "清除定位点"); enabled:!!chart.searchPin; onTriggered:chart.searchPin=null }
            }
        }
    }
    Item {
        id: mapFrame
        Layout.fillWidth: true
        Layout.fillHeight:chart.explorer
        Layout.minimumHeight:chart.explorer ? 120 : implicitHeight
        implicitHeight: Math.max(235, Math.min(chart.docked ? 600 : 420, chart.width * 0.62))
        clip: true
        EarthSurface {
            id:earth; visible:!chart.skyMode; objectName:"earthSurface"; anchors.fill:parent
            longitude:chart.longitude; latitude:chart.latitude; globe:chart.globe; zoom:chart.zoom
            relief:chart.useRelief; placeLabels:chart.showPlaces; regionalLines:chart.showRoads; graticule:chart.showGrid
            daylight:chart.sunlight; chineseNames:app.uiLanguage!=="en"
            onViewChanged:chart.repaint()
            onWidthChanged:chart.repaint()
            onHeightChanged:chart.repaint()
            Timer { running:earth.visible && chart.globe && chart.sunlight; interval:60000; repeat:true; triggeredOnStart:true; onTriggered:earth.refreshSun(chart.exampleEpoch) }
        }
        Canvas {
            id: overlay; visible:!chart.skyMode; anchors.fill:parent
            onPaint: {
                const ctx=getContext("2d"); ctx.reset(); ctx.clearRect(0,0,width,height)
                function line(points,color,elevated,dashed) {
                    if (!points || points.length<2) return
                    ctx.save(); ctx.strokeStyle=color; ctx.lineWidth=elevated ? 2 : 1.5
                    if (dashed) ctx.setLineDash([4,4])
                    ctx.beginPath()
                    function projected(g) { return earth.projectAtAltitude(g.lon,g.lat,elevated ? chart.heightKm(g) : 0) }
                    let prev=points[0], last=projected(prev)
                    ctx.moveTo(last.x,last.y)
                    for (let i=1;i<points.length;++i) {
                        const g=points[i], p=projected(g)
                        if (chart.globe && (p.z<0)!==(last.z<0)) {
                            let lo=0,hi=1, edge=last
                            for (let k=0;k<12;++k) {
                                const f=(lo+hi)/2
                                edge=earth.projectAtAltitude(prev.lon+chart.wrap(g.lon-prev.lon)*f,prev.lat+(g.lat-prev.lat)*f,
                                       elevated ? chart.heightKm(prev)+(chart.heightKm(g)-chart.heightKm(prev))*f : 0)
                                if ((edge.z<0)===(last.z<0)) lo=f; else hi=f
                            }
                            if (p.z<0) { ctx.lineTo(edge.x,edge.y); ctx.moveTo(p.x,p.y) }
                            else { ctx.moveTo(edge.x,edge.y); ctx.lineTo(p.x,p.y) }
                        } else if (p.z<0 || last.z<0) ctx.moveTo(p.x,p.y)
                        else if (!chart.globe && Math.abs(p.x-last.x)>width*chart.zoom*.5) {
                            const period=width*chart.zoom*(p.x>last.x ? 1:-1)
                            ctx.lineTo(p.x-period,p.y); ctx.moveTo(last.x+period,last.y); ctx.lineTo(p.x,p.y)
                        } else ctx.lineTo(p.x,p.y)
                        prev=g; last=p
                    }
                    ctx.stroke(); ctx.restore()
                }
                const colors={}; for (const layer of chart.layers) colors[layer.key]=layer.color
                if (chart.trails && !chart.hiddenKinds.includes("sat")) {
                    if (chart.globe) line(chart.track,"#69ccdc",false,true)
                    line(chart.track,chart.globe ? "#ffd178" : "#823e72",chart.globe,false)
                }
                if (!chart.hiddenKinds.includes("tdoa"))
                    for (const [i,curve] of chart.delayCurves.entries()) line(curve,i ? "#fd9e67" : "#51a5ee",false,false)
                line(chart.propagation,"#fd9e67",false,true)
                for (const m of chart.shown) {
                    if (chart.footprint && m.kind==="sat" && m.altKm>0)
                        line(app.geo.coverage(m.lat,m.lon,m.altKm),"#ff9b60",false,true)
                    if(m.kind==="sample") {
                        const p=chart.locate(m)
                        if(p.z>=0) {
                            ctx.save();ctx.globalAlpha=.42
                            ctx.fillStyle=m.dbfs>-45?"#ff765a":m.dbfs>-75?"#eeca56":"#459cf0"
                            ctx.beginPath();ctx.arc(p.x,p.y,15,0,Math.PI*2);ctx.fill();ctx.restore()
                        }
                    }
                    if (chart.trails) line(m.trail,chart.useRelief && !chart.globe ? "#365d8b" : colors[m.kind],chart.globe,false)
                    if (m.kind==="vor" && isFinite(m.bearing)) line(chart.radialFrom(m),"#865b9e",false,false)
                    if (chart.globe && chart.heightKm(m)>0) {
                        const base=earth.project(m.lon,m.lat), top=chart.locate(m)
                        if (base.z>=0 && top.z>=0 && Math.hypot(base.x-top.x,base.y-top.y)>3) {
                            ctx.save(); ctx.strokeStyle="#b2d8db"; ctx.setLineDash([3,3]); ctx.beginPath(); ctx.moveTo(base.x,base.y); ctx.lineTo(top.x,top.y); ctx.stroke(); ctx.restore()
                        }
                    }
                }
                const icons={adsb:[[0,-8],[2,-2],[8,2],[8,4],[2,2],[2,5],[4,7],[0,6],[-4,7],[-2,5],[-2,2],[-8,4],[-8,2],[-2,-2]],
                             ais:[[0,-7],[5,1],[3,6],[-3,6],[-5,1]], ax25:[[0,-6],[6,0],[0,6],[-6,0]],
                             droneburst:[[-7,-5],[-5,-7],[0,-2],[5,-7],[7,-5],[2,0],[7,5],[5,7],[0,3],[-5,7],[-7,5],[-2,0]],
                             rs41:[[-5,-4],[-3,-7],[3,-7],[5,-4],[4,0],[1,4],[1,7],[-1,7],[-1,4],[-4,0]],
                             vor:[[-6,-3],[0,-6],[6,-3],[6,3],[0,6],[-6,3]], sat:[[-7,-3],[-3,-3],[-3,-1],[3,-1],[3,-3],[7,-3],[7,3],[3,3],[3,1],[-3,1],[-3,3],[-7,3]],
                             tdoa:[[0,-7],[7,0],[0,7],[-7,0]],
                             site:[[-2,-6],[2,-6],[2,-2],[6,-2],[6,2],[2,2],[2,6],[-2,6],[-2,2],[-6,2],[-6,-2],[-2,-2]]}
                const boxes=[]
                ctx.font="12px sans-serif"
                for (const m of chart.shown) {
                    const p=chart.locate(m)
                    if (p.z<0 || p.x<0 || p.x>width || p.y<0 || p.y>height) continue
                    const shape=icons[m.kind] || icons.ax25
                    ctx.save(); ctx.translate(p.x,p.y); ctx.fillStyle=colors[m.kind] || "white"; ctx.strokeStyle="#102130"; ctx.lineWidth=1.2
                    ctx.save()
                    if (m.course !== undefined) {
                        // Project a short course segment to account for globe rotation and pixel aspect ratio.
                        const rad = Math.PI/180, angle = m.course*rad
                        const end = earth.projectAtAltitude(m.lon + .001*Math.sin(angle)/Math.max(.0001,Math.cos(m.lat*rad)), m.lat + .001*Math.cos(angle),chart.heightKm(m))
                        let dx = end.x-p.x
                        if (!chart.globe) dx -= Math.round(dx/(width*chart.zoom))*width*chart.zoom
                        ctx.rotate(Math.atan2(dx, p.y-end.y))
                    }
                    ctx.beginPath(); for(let i=0;i<shape.length;++i) {const a=shape[i];if(i)ctx.lineTo(a[0],a[1]);else ctx.moveTo(a[0],a[1])} ctx.closePath();ctx.fill();ctx.stroke();ctx.restore()
                    if (m.uid===chart.selectedUid) {
                        ctx.beginPath(); ctx.arc(0,0,11,0,2*Math.PI); ctx.strokeStyle="#ffffff"; ctx.stroke()
                        ctx.restore()
                        continue
                    }
                    if (chart.showLabels && boxes.length<100) {
                        const label=String(m.call || m.id).slice(0,36), tw=ctx.measureText(label).width
                        const dx=p.x+tw+16>width ? -tw-12 : 10, dy=p.y<19 ? 4 : -17
                        const box={x:p.x+dx-3,y:p.y+dy,w:tw+6,h:16}
                        if (!boxes.some(b => box.x<b.x+b.w && box.x+box.w>b.x && box.y<b.y+b.h && box.y+box.h>b.y)) {
                            boxes.push(box);ctx.fillStyle="#203340";ctx.fillRect(dx-3,dy,tw+6,16)
                            ctx.fillStyle="#f7f3dd";ctx.fillText(label,dx,dy+12)
                        }
                    }
                    ctx.restore()
                }
            }
        }
        MapCallout {
            surface: earth
            fix: chart.selected
            altitudeKm: chart.selected ? chart.heightKm(chart.selected) : 0
            measurements: chart.selected ? chart.trafficText(chart.selected) : ""
        }
        MouseArea {
            id: gesture; visible:!chart.skyMode; objectName:"mapGestures"; anchors.fill:parent; preventStealing:true
            property point start; property point last; property bool dragged:false
            cursorShape: pressed && dragged ? Qt.ClosedHandCursor : Qt.OpenHandCursor
            onPressed: e=>{start=Qt.point(e.x,e.y);last=start;dragged=false}
            onPositionChanged: e=>{
                if (!pressed) return
                if (Math.hypot(e.x-start.x,e.y-start.y)>3) dragged=true
                if (!dragged) return
                chart.following=false
                const dx=e.x-last.x, dy=e.y-last.y
                if (chart.globe) {
                    const step=136/(Math.min(width,height)*chart.zoom)
                    chart.setCenter(chart.longitude-dx*step,chart.latitude+dy*step)
                } else {
                    const c=earth.flatCenterFor(chart.longitude,chart.latitude,width/2+dx,height/2+dy,chart.zoom)
                    chart.setCenter(c.x,c.y)
                }
                last=Qt.point(e.x,e.y)
            }
            onReleased:e=>{if(!dragged) chart.pick(e.x,e.y)}
        }
        Rectangle {
            visible:earth.streets && !chart.skyMode; anchors.bottom:parent.bottom; anchors.right:parent.right; anchors.margins:4
            width:streetCredit.implicitWidth+8; height:streetCredit.implicitHeight+3; color:"#eaf1f3"; radius:2
            Text { id:streetCredit; anchors.centerIn:parent; text:'<a href="https://www.openstreetmap.org/copyright">© OpenStreetMap contributors</a>'; font.pixelSize:11; linkColor:"#1a455a"; onLinkActivated:link=>Qt.openUrlExternally(link) }
        }
        Column {
            visible:!chart.skyMode; anchors.right:parent.right; anchors.top:parent.top; anchors.margins:7; spacing:3
            component NavButton: FlatButton { compact:true; width:Math.round(44*Theme.uiScale); height:Math.round(27*Theme.uiScale) }
            NavButton { label:"+"; enabled:chart.zoom<chart.maxZoom; Accessible.name:qsTranslate("SDRX", "放大地图"); onClicked:chart.magnify(1.6,earth.width/2,earth.height/2) }
            NavButton { label:"−"; enabled:chart.zoom>chart.minZoom; Accessible.name:qsTranslate("SDRX", "缩小地图"); onClicked:chart.magnify(1/1.6,earth.width/2,earth.height/2) }
            NavButton { label:qsTranslate("SDRX", "全球"); onClicked:{chart.following=false;chart.zoom=1;chart.setCenter(chart.globe?chart.longitude:0,chart.globe?chart.latitude:0)} }
        }
        Rectangle {
            visible:chart.searching && searchField.text.trim().length>0 && !chart.skyMode
            anchors.top:parent.top; anchors.left:parent.left; anchors.margins:2; width:Math.min(parent.width-4,340*Theme.uiScale)
            height:Math.min(parent.height-4,(chart.results.length || 1)*30*Theme.uiScale+2); clip:true
            color:Theme.surface; border.color:Theme.border; radius:3
            ListView {
                anchors.fill:parent; anchors.margins:1; clip:true; model:chart.results; currentIndex:chart.suggestion
                delegate:ItemDelegate {
                    required property var modelData; required property int index
                    width:ListView.view.width; height:30*Theme.uiScale
                    background:Rectangle {color:index===chart.suggestion ? Theme.accentSoft : Theme.surface}
                    contentItem:Text {text:(modelData.call || modelData.id)+"  ·  "+(modelData.source || chart.layerName(modelData)); textFormat:Text.PlainText; color:Theme.text; verticalAlignment:Text.AlignVCenter; elide:Text.ElideRight}
                    onClicked:chart.chooseResult(modelData)
                }
            }
            Text { visible:!chart.results.length; anchors.centerIn:parent; color:Theme.textMuted; text:qsTranslate("SDRX", "没有匹配的目标或地名") }
        }
        Rectangle {
            visible:chart.globe && !chart.skyMode && chart.showPassPlot && !!chart.passForecast.passPath && chart.passForecast.passPath.length>1
                    && parent.width>=660*Theme.uiScale && parent.height>=295*Theme.uiScale && !chart.searching
            anchors.left:parent.left; anchors.bottom:parent.bottom; anchors.leftMargin:8; anchors.bottomMargin:40
            width:insetPlot.implicitWidth+14; height:insetPlot.implicitHeight+12; radius:5; color:Theme.surface; border.color:Theme.border
            PassPlot { id:insetPlot; objectName:"mapPassInset"; anchors.centerIn:parent; compact:true; forecast:chart.passForecast }
        }
        FlatButton {
            visible:!!chart.exampleDate && !chart.skyMode && !chart.searching; anchors.left:parent.left; anchors.top:parent.top; anchors.margins:5
            label:qsTranslate("SDRX", "历史示例")+"  ·  "+chart.exampleDate+"  ×"; compact:true; onClicked:chart.exampleRequested()
        }
        SkyView { id:sky; objectName:"stationSky"; visible:chart.skyMode; anchors.fill:parent; bodies:chart.skyObjects }
        WheelHandler {
            target: null
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            acceptedModifiers: Qt.NoModifier
            enabled: !!chart.scrollViewport && !chart.searching
            onWheel: event => {
                const view = chart.scrollViewport
                const delta = event.pixelDelta.y || event.angleDelta.y / 120 * Qt.styleHints.wheelScrollLines * (Theme.bodySize + 4)
                if (!delta) return
                view.cancelFlick()
                const end = view.originY + Math.max(0, view.contentHeight - view.height)
                view.contentY = Math.max(view.originY, Math.min(end, view.contentY - delta))
                event.accepted = true
            }
        }
        WheelHandler {
            target: null
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            acceptedModifiers: Qt.ControlModifier
            enabled: !chart.skyMode
            onWheel: event => {
                const delta = event.angleDelta.y ? event.angleDelta.y / 120 : event.pixelDelta.y / 40
                if (delta) chart.magnify(Math.pow(1.35, delta), event.x, event.y)
                event.accepted = true
            }
        }
    }
    RowLayout {
        visible: !!chart.selected && ["adsb","ais"].includes(chart.selected.kind); Layout.fillWidth:true
        FlatButton { label:qsTranslate("SDRX", "查询登记资料"); enabled:!chart.details.busy; onClicked:app.lookupTarget(chart.selected.kind,String(chart.selected.id),chart.selected.call||"") }
        FlatButton { visible:!!chart.details.photo; label:qsTranslate("SDRX", "飞机照片"); onClicked:Qt.openUrlExternally(chart.details.photo) }
    }
    Text { visible:!!chart.details.text || !!chart.details.status; Layout.fillWidth:true; wrapMode:Text.Wrap; textFormat:Text.PlainText; color:Theme.textMuted; text:[chart.details.text,chart.details.source,chart.details.utc,chart.details.status].filter(Boolean).join(" · ") }
    Text {
        objectName: "mapSummary"
        visible:!chart.explorer
        Layout.fillWidth:true; wrapMode:Text.Wrap; textFormat:Text.PlainText; color:chart.selected ? Theme.text : Theme.textMuted; font.pixelSize:Theme.smallSize
        text:chart.skyMode ? (sky.selected ? sky.selected.id+qsTranslate("SDRX", "   ·   方位 ")+sky.selected.az.toFixed(1)+qsTranslate("SDRX", "°   仰角 ")+sky.selected.el.toFixed(1)+"°" : qsTranslate("SDRX", "地平线以上  ")+sky.aboveHorizon.map(b=>b.id).join("、")) : chart.selected ? [chart.selected.id,chart.selected.call,chart.selected.source,chart.trafficText(chart.selected), Number(chart.selected.lat).toFixed(5)+"°, "+Number(chart.selected.lon).toFixed(5)+"°",chart.selected.time?new Date(chart.selected.time).toISOString().slice(11,19)+" UTC":"",chart.rangeFromSite(chart.selected),chart.selected.detail].filter(Boolean).join("  ·  ")
                            : qsTranslate("SDRX", "%1 个目标 · Natural Earth").arg(chart.shown.length)
    }
    Text { visible:!chart.skyMode && earth.streets && !!earth.streetError; text:earth.streetError; color:Theme.warning; font.pixelSize:Theme.smallSize; Layout.fillWidth:true; wrapMode:Text.Wrap }
    Text { visible:!chart.skyMode && !earth.streets && chart.hasTiles; Layout.fillWidth:true; wrapMode:Text.Wrap; textFormat:Text.PlainText; color:Theme.textMuted; font.pixelSize:Theme.smallSize; text:earth.tileCredit }
    ColumnLayout {
        visible:!chart.explorer && !chart.skyMode && chart.shown.length>0; spacing:1; Layout.fillWidth:true
        readonly property bool wide:width>410*Theme.uiScale
        id:trafficTable
        component Cell: Text {
            textFormat:Text.PlainText; font.family:Theme.fontSans; font.pixelSize:Theme.smallSize; color:Theme.text
            verticalAlignment:Text.AlignVCenter; elide:Text.ElideRight; Layout.fillWidth:true; Layout.preferredWidth:68
        }
        RowLayout {
            Layout.fillWidth:true; spacing:6; Layout.leftMargin:6; Layout.rightMargin:6
            Cell { text:qsTranslate("SDRX", "目标 / 呼号"); color:Theme.textMuted; Layout.preferredWidth:112 }
            Cell { text:qsTranslate("SDRX", "高度"); color:Theme.textMuted }
            Cell { text:qsTranslate("SDRX", "地速"); color:Theme.textMuted }
            Cell { visible:trafficTable.wide; text:qsTranslate("SDRX", "航迹角"); color:Theme.textMuted }
            Cell { text:qsTranslate("SDRX", "来源"); color:Theme.textMuted }
        }
        ListView {
            objectName:"mapTargetTable"; Layout.fillWidth:true; Layout.preferredHeight:Math.min(4 * 26 * Theme.uiScale, contentHeight); clip:true
            model:chart.shown; ScrollBar.vertical:ScrollBar { }
            delegate:ItemDelegate {
                required property var modelData; required property int index
                width:ListView.view.width; height:26*Theme.uiScale; padding:0
                background:Rectangle { color:modelData.uid===chart.selectedUid ? Theme.accentSoft : (index%2 ? Theme.surface : Theme.surfaceAlt) }
                contentItem:RowLayout {
                    spacing:6
                    Cell { text:modelData.call || modelData.id; Layout.leftMargin:6; Layout.preferredWidth:112; font.bold:modelData.uid===chart.selectedUid }
                    Cell { text:modelData.altFt!==undefined ? Math.round(modelData.altFt)+" ft" : modelData.altKm!==undefined ? Math.round(modelData.altKm)+" km" : "—" }
                    Cell { text:modelData.speedKt!==undefined ? Number(modelData.speedKt).toFixed(1)+" kn" : "—" }
                    Cell { visible:trafficTable.wide; text:modelData.course!==undefined ? Math.round(modelData.course)+"°" : "—" }
                    Cell { Layout.rightMargin:6; text:modelData.source || chart.layerName(modelData) }
                }
                onClicked:chart.focusFix(modelData)
            }
        }
    }
}
