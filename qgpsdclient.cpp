#include "qgpsdclient.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {
const QByteArray kWatchCommand = QByteArrayLiteral("?WATCH={\"enable\":true,\"json\":true,\"scaled\":true};\n");

double normalizeAzimuth(double az)
{
    double normalized = std::fmod(az, 360.0);
    if (normalized < 0.0) {
        normalized += 360.0;
    }
    return normalized;
}
} // namespace

QGpsdClient::QGpsdClient(QObject *parent)
    : QObject(parent)
    , m_port(2947)
{
#ifndef Q_OS_WASM
    connect(&m_socket, &QTcpSocket::connected, this, &QGpsdClient::onConnected);
    connect(&m_socket, &QTcpSocket::disconnected, this, &QGpsdClient::onDisconnected);
    connect(&m_socket, &QTcpSocket::readyRead, this, &QGpsdClient::onReadyRead);
    connect(&m_socket, &QTcpSocket::errorOccurred, this, &QGpsdClient::onErrorOccurred);
#endif

#ifdef XGPS_HAS_WEBSOCKETS
    connect(&m_webSocket, &QWebSocket::connected, this, &QGpsdClient::onWebSocketConnected);
    connect(&m_webSocket, &QWebSocket::disconnected, this, &QGpsdClient::onWebSocketDisconnected);
    connect(&m_webSocket, &QWebSocket::textMessageReceived,
            this, &QGpsdClient::onWebSocketTextMessageReceived);
    connect(&m_webSocket, &QWebSocket::binaryMessageReceived,
            this, &QGpsdClient::onWebSocketBinaryMessageReceived);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(&m_webSocket, &QWebSocket::errorOccurred,
            this, &QGpsdClient::onWebSocketErrorOccurred);
#else
    connect(&m_webSocket, qOverload<QAbstractSocket::SocketError>(&QWebSocket::error),
            this, &QGpsdClient::onWebSocketErrorOccurred);
#endif
#endif

    m_demoTimer.setInterval(1000);
    connect(&m_demoTimer, &QTimer::timeout, this, &QGpsdClient::emitDemoTick);
}

bool QGpsdClient::isWebSocketAddress(const QString &host)
{
    const QString trimmed = host.trimmed();
    return trimmed.startsWith(QStringLiteral("ws://"), Qt::CaseInsensitive)
           || trimmed.startsWith(QStringLiteral("wss://"), Qt::CaseInsensitive);
}

bool QGpsdClient::supportsWebSockets()
{
#ifdef XGPS_HAS_WEBSOCKETS
    return true;
#else
    return false;
#endif
}

QUrl QGpsdClient::resolveWebSocketUrl(const QString &host, quint16 port) const
{
    const QString trimmed = host.trimmed();
    if (isWebSocketAddress(trimmed)) {
        return QUrl(trimmed);
    }

    const QString lower = trimmed.toLower();
    const bool isLocal = lower.isEmpty()
                         || lower == QStringLiteral("localhost")
                         || lower == QStringLiteral("127.0.0.1")
                         || lower == QStringLiteral("::1")
                         || lower == QStringLiteral("[::1]");

    QUrl url;
    url.setScheme(isLocal ? QStringLiteral("ws") : QStringLiteral("wss"));
    url.setHost(trimmed.isEmpty() ? QStringLiteral("localhost") : trimmed);
    if (port > 0) {
        url.setPort(port);
    }
    return url;
}

void QGpsdClient::connectToServer(const QString &host, quint16 port)
{
    if (isDemoRunning()) {
        stopDemo();
    }

    m_host = host.trimmed();
    m_port = port;
    m_buffer.clear();

#ifndef Q_OS_WASM
    if (m_socket.state() != QAbstractSocket::UnconnectedState) {
        m_socket.abort();
    }
#endif
#ifdef XGPS_HAS_WEBSOCKETS
    if (m_webSocket.state() != QAbstractSocket::UnconnectedState) {
        m_webSocket.abort();
    }
#endif

    const bool useWebSocket =
#ifdef Q_OS_WASM
        true;
#else
        isWebSocketAddress(m_host);
#endif

    if (useWebSocket) {
#ifdef XGPS_HAS_WEBSOCKETS
        m_wsUrl = resolveWebSocketUrl(m_host, m_port);
        if (!m_wsUrl.isValid() || m_wsUrl.host().isEmpty()) {
            m_transportMode = TransportMode::None;
            emit statusMessage(QStringLiteral("gpsd error: Invalid WebSocket URL"));
            emit connectionStateChanged(false);
            return;
        }

        m_transportMode = TransportMode::WebSocket;
        emit statusMessage(QStringLiteral("Connecting to gpsd %1").arg(m_wsUrl.toString()));
        m_webSocket.open(m_wsUrl);
#else
        m_transportMode = TransportMode::None;
        emit statusMessage(QStringLiteral("gpsd error: WebSocket support is not enabled in this build"));
        emit connectionStateChanged(false);
#endif
        return;
    }

#ifndef Q_OS_WASM
    m_transportMode = TransportMode::Tcp;
    emit statusMessage(QStringLiteral("Connecting to gpsd %1:%2").arg(m_host).arg(m_port));
    m_socket.connectToHost(m_host, m_port);
#endif
}

void QGpsdClient::disconnectFromServer()
{
#ifdef XGPS_HAS_WEBSOCKETS
    if (m_transportMode == TransportMode::WebSocket) {
        if (m_webSocket.state() == QAbstractSocket::UnconnectedState) {
            m_transportMode = TransportMode::None;
            emit statusMessage(QStringLiteral("Disconnected from gpsd"));
            emit connectionStateChanged(false);
            return;
        }
        m_webSocket.close();
        return;
    }
#endif

#ifndef Q_OS_WASM
    if (m_socket.state() == QAbstractSocket::UnconnectedState) {
        m_transportMode = TransportMode::None;
        emit statusMessage(QStringLiteral("Disconnected from gpsd"));
        emit connectionStateChanged(false);
        return;
    }

    m_socket.disconnectFromHost();
#else
    m_transportMode = TransportMode::None;
    emit statusMessage(QStringLiteral("Disconnected from gpsd"));
    emit connectionStateChanged(false);
#endif
}

bool QGpsdClient::isConnected() const
{
#ifdef XGPS_HAS_WEBSOCKETS
    if (m_transportMode == TransportMode::WebSocket) {
        return m_webSocket.state() == QAbstractSocket::ConnectedState;
    }
#endif

#ifndef Q_OS_WASM
    if (m_transportMode == TransportMode::Tcp) {
        return m_socket.state() == QAbstractSocket::ConnectedState;
    }
#endif

    return false;
}

bool QGpsdClient::isConnecting() const
{
#ifdef XGPS_HAS_WEBSOCKETS
    if (m_transportMode == TransportMode::WebSocket) {
        return m_webSocket.state() == QAbstractSocket::ConnectingState
               || m_webSocket.state() == QAbstractSocket::HostLookupState;
    }
#endif

#ifndef Q_OS_WASM
    if (m_transportMode == TransportMode::Tcp) {
        return m_socket.state() == QAbstractSocket::ConnectingState
               || m_socket.state() == QAbstractSocket::HostLookupState;
    }
#endif

    return false;
}

void QGpsdClient::startDemo()
{
    if (isDemoRunning()) {
        return;
    }

    if (isConnected() || isConnecting()) {
        disconnectFromServer();
    }

    m_buffer.clear();
    m_demoTick = 0;
    m_demoTimer.start();
    emit demoStateChanged(true);
    emit statusMessage(QStringLiteral("Demo mode running (simulated gpsd stream)"));
    emitDemoTick();
}

void QGpsdClient::stopDemo()
{
    if (!isDemoRunning()) {
        return;
    }

    m_demoTimer.stop();
    emit demoStateChanged(false);
    emit statusMessage(QStringLiteral("Demo mode stopped"));
}

bool QGpsdClient::isDemoRunning() const
{
    return m_demoTimer.isActive();
}

#ifndef Q_OS_WASM
void QGpsdClient::onConnected()
{
    m_socket.write(kWatchCommand);
    emit statusMessage(QStringLiteral("Connected to gpsd %1:%2").arg(m_host).arg(m_port));
    emit connectionStateChanged(true);
}

void QGpsdClient::onDisconnected()
{
    if (m_transportMode == TransportMode::Tcp) {
        m_transportMode = TransportMode::None;
    }
    emit statusMessage(QStringLiteral("Disconnected from gpsd"));
    emit connectionStateChanged(false);
}

void QGpsdClient::onErrorOccurred(QAbstractSocket::SocketError error)
{
    Q_UNUSED(error);
    emit statusMessage(QStringLiteral("gpsd error: %1").arg(m_socket.errorString()));
    emit connectionStateChanged(false);
}

void QGpsdClient::onReadyRead()
{
    appendIncomingData(m_socket.readAll());
}
#endif

#ifdef XGPS_HAS_WEBSOCKETS
void QGpsdClient::onWebSocketConnected()
{
    m_webSocket.sendTextMessage(QString::fromLatin1(kWatchCommand));
    emit statusMessage(QStringLiteral("Connected to gpsd %1").arg(m_wsUrl.toString()));
    emit connectionStateChanged(true);
}

void QGpsdClient::onWebSocketDisconnected()
{
    if (m_transportMode == TransportMode::WebSocket) {
        m_transportMode = TransportMode::None;
    }
    emit statusMessage(QStringLiteral("Disconnected from gpsd"));
    emit connectionStateChanged(false);
}

void QGpsdClient::onWebSocketErrorOccurred(QAbstractSocket::SocketError error)
{
    Q_UNUSED(error);
    emit statusMessage(QStringLiteral("gpsd error: %1").arg(m_webSocket.errorString()));
    emit connectionStateChanged(false);
}

void QGpsdClient::onWebSocketTextMessageReceived(const QString &message)
{
    QByteArray payload = message.toUtf8();
    const QByteArray trimmed = payload.trimmed();
    if (!payload.contains('\n') && trimmed.startsWith('{') && trimmed.endsWith('}')) {
        payload.append('\n');
    }
    appendIncomingData(payload);
}

void QGpsdClient::onWebSocketBinaryMessageReceived(const QByteArray &message)
{
    QByteArray payload = message;
    const QByteArray trimmed = payload.trimmed();
    if (!payload.contains('\n') && trimmed.startsWith('{') && trimmed.endsWith('}')) {
        payload.append('\n');
    }
    appendIncomingData(payload);
}
#endif

void QGpsdClient::emitDemoTick()
{
    const double t = static_cast<double>(m_demoTick);
    const QString isoTime = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);

    // Simulated position slowly orbiting around Tokyo Station
    const double angle = t * 0.04;
    const double lat = 35.681236 + 0.00045 * std::sin(angle);
    const double lon = 139.767125 + 0.00055 * std::cos(angle);
    const double alt = 42.5 + 1.8 * std::sin(t * 0.12);
    const double speed = 3.2 + 0.6 * std::sin(t * 0.2);
    const double track = normalizeAzimuth(qRadiansToDegrees(std::atan2(
        -0.00055 * std::sin(angle),
        0.00045 * std::cos(angle))));
    const double climb = 0.15 * std::cos(t * 0.12);

    QJsonObject tpv;
    tpv.insert(QStringLiteral("class"), QStringLiteral("TPV"));
    tpv.insert(QStringLiteral("device"), QStringLiteral("demo://simulated-gnss"));
    tpv.insert(QStringLiteral("mode"), 3);
    tpv.insert(QStringLiteral("time"), isoTime);
    tpv.insert(QStringLiteral("lat"), lat);
    tpv.insert(QStringLiteral("lon"), lon);
    tpv.insert(QStringLiteral("altHAE"), alt);
    tpv.insert(QStringLiteral("speed"), speed);
    tpv.insert(QStringLiteral("track"), track);
    tpv.insert(QStringLiteral("climb"), climb);

    struct DemoSatSpec {
        int gnssid;
        int svid;
        int prn;
        int sigid;
        double baseEl;
        double baseAz;
        double elAmp;
        double azRate;
        double baseSs;
        int qual;
        double prRes;
        int health;
        bool used;
    };

    static const DemoSatSpec kSpecs[] = {
        {0, 3,   3,   0, 68.0,  32.0, 4.0,  0.35, 44.0, 7,  0.4, 1, true},   // GPS
        {0, 14,  14,  0, 52.0, 128.0, 5.0,  0.28, 39.5, 7, -0.8, 1, true},   // GPS
        {0, 22,  22,  0, 31.0, 215.0, 6.0, -0.32, 34.0, 6,  1.2, 1, true},   // GPS
        {0, 28,  28,  0, 14.0, 305.0, 3.0,  0.22, 23.0, 5,  3.5, 1, false},  // GPS
        {1, 137, 137, 0, 46.0, 182.0, 0.4,  0.02, 37.5, 6,  0.6, 1, true},   // SBAS
        {2, 7,   307, 0, 61.0, 265.0, 4.5,  0.30, 42.5, 7, -0.3, 1, true},   // Galileo
        {2, 19,  319, 0, 27.0,  78.0, 5.5, -0.25, 32.0, 6,  1.6, 1, true},   // Galileo
        {3, 11,  411, 0, 48.0, 162.0, 3.5,  0.18, 40.5, 7,  0.5, 1, true},   // BeiDou
        {3, 25,  425, 0, 21.0, 340.0, 4.0,  0.24, 28.0, 5, -2.1, 1, false},  // BeiDou
        {5, 193, 193, 0, 79.0, 195.0, 2.5,  0.15, 46.5, 7,  0.2, 1, true},   // QZSS
        {5, 194, 194, 0, 58.0, 155.0, 3.0, -0.12, 41.0, 7, -0.4, 1, true},   // QZSS
        {6, 5,   69,  0, 42.0, 312.0, 5.0,  0.40, 36.5, 6,  0.9, 1, true},   // GLONASS
        {6, 18,  82,  0, 17.0,  48.0, 3.5, -0.30, 19.0, 4,  4.2, 1, false},  // GLONASS
        {7, 4,   4,   0, 10.0, 248.0, 2.0,  0.10, 11.0, 3,  6.8, 2, false},  // IRNSS
    };

    QJsonArray satellites;
    int index = 0;
    for (const DemoSatSpec &spec : kSpecs) {
        const double phase = t * 0.08 + index * 0.7;
        const double el = std::clamp(spec.baseEl + spec.elAmp * std::sin(phase), 3.0, 88.0);
        const double az = normalizeAzimuth(spec.baseAz + t * spec.azRate);
        const double ss = std::clamp(spec.baseSs + 2.5 * std::sin(t * 0.25 + index), 5.0, 50.0);
        const double prRes = spec.prRes + 0.4 * std::cos(t * 0.3 + index);
        const bool used = spec.used && ss >= 26.0;

        QJsonObject sat;
        sat.insert(QStringLiteral("gnssid"), spec.gnssid);
        sat.insert(QStringLiteral("svid"), spec.svid);
        sat.insert(QStringLiteral("PRN"), spec.prn);
        sat.insert(QStringLiteral("sigid"), spec.sigid);
        sat.insert(QStringLiteral("el"), std::round(el * 10.0) / 10.0);
        sat.insert(QStringLiteral("az"), std::round(az * 10.0) / 10.0);
        sat.insert(QStringLiteral("ss"), std::round(ss * 10.0) / 10.0);
        sat.insert(QStringLiteral("qual"), spec.qual);
        sat.insert(QStringLiteral("prRes"), std::round(prRes * 10.0) / 10.0);
        sat.insert(QStringLiteral("health"), spec.health);
        sat.insert(QStringLiteral("used"), used);
        satellites.append(sat);
        ++index;
    }

    QJsonObject sky;
    sky.insert(QStringLiteral("class"), QStringLiteral("SKY"));
    sky.insert(QStringLiteral("device"), QStringLiteral("demo://simulated-gnss"));
    sky.insert(QStringLiteral("time"), isoTime);
    sky.insert(QStringLiteral("satellites"), satellites);

    const QByteArray tpvLine = QJsonDocument(tpv).toJson(QJsonDocument::Compact);
    const QByteArray skyLine = QJsonDocument(sky).toJson(QJsonDocument::Compact);

    emit rawJsonReceived(QString::fromUtf8(tpvLine));
    processLine(tpvLine);

    emit rawJsonReceived(QString::fromUtf8(skyLine));
    processLine(skyLine);

    ++m_demoTick;
}

void QGpsdClient::appendIncomingData(const QByteArray &data)
{
    m_buffer.append(data);

    int newline = m_buffer.indexOf('\n');
    while (newline >= 0) {
        const QByteArray line = m_buffer.left(newline).trimmed();
        m_buffer.remove(0, newline + 1);

        if (!line.isEmpty()) {
            emit rawJsonReceived(QString::fromUtf8(line));
            processLine(line);
        }

        newline = m_buffer.indexOf('\n');
    }
}

void QGpsdClient::processLine(const QByteArray &line)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        emit statusMessage(QStringLiteral("Ignored invalid gpsd JSON"));
        return;
    }

    const QJsonObject object = document.object();
    const QString packetClass = object.value(QStringLiteral("class")).toString();

    if (packetClass == QStringLiteral("SKY")) {
        processSky(object);
    } else if (packetClass == QStringLiteral("TPV")) {
        processTpv(object);
    }
}

void QGpsdClient::processSky(const QJsonObject &sky)
{
    if (!sky.contains(QStringLiteral("satellites"))
        || !sky.value(QStringLiteral("satellites")).isArray()) {
        return;
    }

    const QJsonArray satelliteArray = sky.value(QStringLiteral("satellites")).toArray();
    if (satelliteArray.isEmpty()) {
        return;
    }

    QList<QGpsSatItem::Data> satellites;
    satellites.reserve(satelliteArray.size());

    for (const QJsonValue &value : satelliteArray) {
        if (!value.isObject()) {
            continue;
        }
        satellites.append(satelliteFromJson(value.toObject()));
    }

    emit satellitesUpdated(satellites);
    emit statusMessage(isDemoRunning()
                           ? QStringLiteral("Demo SKY: %1 satellites").arg(satellites.size())
                           : QStringLiteral("SKY: %1 satellites").arg(satellites.size()));
}

void QGpsdClient::processTpv(const QJsonObject &tpv)
{
    QGpsTpvData data;
    data.time = tpv.value(QStringLiteral("time")).toString();
    data.mode = tpv.value(QStringLiteral("mode")).toInt(0);

    data.hasLat = tpv.contains(QStringLiteral("lat"));
    data.hasLon = tpv.contains(QStringLiteral("lon"));
    data.hasAlt = tpv.contains(QStringLiteral("altHAE"))
                  || tpv.contains(QStringLiteral("altMSL"))
                  || tpv.contains(QStringLiteral("alt"));
    data.hasSpeed = tpv.contains(QStringLiteral("speed"));
    data.hasTrack = tpv.contains(QStringLiteral("track"));
    data.hasClimb = tpv.contains(QStringLiteral("climb"));

    data.lat = tpv.value(QStringLiteral("lat")).toDouble();
    data.lon = tpv.value(QStringLiteral("lon")).toDouble();
    if (tpv.contains(QStringLiteral("altHAE"))) {
        data.alt = tpv.value(QStringLiteral("altHAE")).toDouble();
    } else if (tpv.contains(QStringLiteral("altMSL"))) {
        data.alt = tpv.value(QStringLiteral("altMSL")).toDouble();
    } else {
        data.alt = tpv.value(QStringLiteral("alt")).toDouble();
    }
    data.speed = tpv.value(QStringLiteral("speed")).toDouble();
    data.track = tpv.value(QStringLiteral("track")).toDouble();
    data.climb = tpv.value(QStringLiteral("climb")).toDouble();

    emit tpvUpdated(data);
}

QGpsSatItem::Data QGpsdClient::satelliteFromJson(const QJsonObject &object) const
{
    QGpsSatItem::Data satellite;
    satellite.type = gnssTypeFromJson(object);
    satellite.svid = object.value(QStringLiteral("svid")).toInt(0);
    satellite.PRN = object.value(QStringLiteral("PRN")).toInt(satellite.svid);
    satellite.sigid = object.value(QStringLiteral("sigid")).toInt(0);
    satellite.Elev = static_cast<float>(object.value(QStringLiteral("el")).toDouble(0.0));
    satellite.az = static_cast<float>(object.value(QStringLiteral("az")).toDouble(0.0));
    satellite.ss = static_cast<float>(object.value(QStringLiteral("ss")).toDouble(0.0));
    satellite.qual = static_cast<float>(object.value(QStringLiteral("qual")).toDouble(0.0));
    satellite.qrRes = static_cast<float>(object.value(QStringLiteral("prRes")).toDouble(0.0));
    satellite.used = object.value(QStringLiteral("used")).toBool(false);
    satellite.health = object.value(QStringLiteral("health")).toInt(0);
    satellite.hasSigid = object.contains(QStringLiteral("sigid"));
    satellite.hasQual = object.contains(QStringLiteral("qual"));
    satellite.hasPrRes = object.contains(QStringLiteral("prRes"));
    satellite.hasHealth = object.contains(QStringLiteral("health"));
    return satellite;
}

QGpsSatItem::QGnnsType QGpsdClient::gnssTypeFromJson(const QJsonObject &object) const
{
    if (object.contains(QStringLiteral("gnssid"))) {
        switch (object.value(QStringLiteral("gnssid")).toInt()) {
        case 0:
            return QGpsSatItem::GPS;
        case 1:
            return QGpsSatItem::SBAS;
        case 2:
            return QGpsSatItem::Galileo;
        case 3:
            return QGpsSatItem::BeiDou;
        case 4:
            return QGpsSatItem::IMES;
        case 5:
            return QGpsSatItem::QZSS;
        case 6:
            return QGpsSatItem::GLONASS;
        case 7:
            return QGpsSatItem::IRNSS;
        default:
            return QGpsSatItem::GPS;
        }
    }

    const int prn = object.value(QStringLiteral("PRN")).toInt();
    if (prn >= 65 && prn <= 96) {
        return QGpsSatItem::GLONASS;
    }
    if (prn >= 120 && prn <= 158) {
        return QGpsSatItem::SBAS;
    }
    if (prn >= 193 && prn <= 199) {
        return QGpsSatItem::QZSS;
    }
    if (prn >= 301 && prn <= 336) {
        return QGpsSatItem::Galileo;
    }
    if (prn >= 401 && prn <= 437) {
        return QGpsSatItem::BeiDou;
    }

    return QGpsSatItem::GPS;
}
