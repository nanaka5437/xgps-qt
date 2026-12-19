#ifndef QGPSDCLIENT_H
#define QGPSDCLIENT_H

#include "qgpssatitem.h"

#include <QAbstractSocket>
#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>

#ifndef Q_OS_WASM
#include <QTcpSocket>
#endif

#ifdef XGPS_HAS_WEBSOCKETS
#include <QWebSocket>
#endif

class QJsonObject;

struct QGpsTpvData
{
    QString time;
    int mode = 0;
    double lat = 0.0;
    double lon = 0.0;
    double alt = 0.0;
    double speed = 0.0;
    double track = 0.0;
    double climb = 0.0;
    bool hasLat = false;
    bool hasLon = false;
    bool hasAlt = false;
    bool hasSpeed = false;
    bool hasTrack = false;
    bool hasClimb = false;
};

class QGpsdClient : public QObject
{
    Q_OBJECT

public:
    explicit QGpsdClient(QObject *parent = nullptr);

    void connectToServer(const QString &host, quint16 port = 2947);
    void disconnectFromServer();
    bool isConnected() const;
    bool isConnecting() const;

    void startDemo();
    void stopDemo();
    bool isDemoRunning() const;

    static bool isWebSocketAddress(const QString &host);
    static bool supportsWebSockets();

signals:
    void satellitesUpdated(const QList<QGpsSatItem::Data> &satellites);
    void tpvUpdated(const QGpsTpvData &tpv);
    void rawJsonReceived(const QString &line);
    void statusMessage(const QString &message);
    void connectionStateChanged(bool connected);
    void demoStateChanged(bool running);

private slots:
#ifndef Q_OS_WASM
    void onConnected();
    void onDisconnected();
    void onErrorOccurred(QAbstractSocket::SocketError error);
    void onReadyRead();
#endif

#ifdef XGPS_HAS_WEBSOCKETS
    void onWebSocketConnected();
    void onWebSocketDisconnected();
    void onWebSocketErrorOccurred(QAbstractSocket::SocketError error);
    void onWebSocketTextMessageReceived(const QString &message);
    void onWebSocketBinaryMessageReceived(const QByteArray &message);
#endif

    void emitDemoTick();

private:
    enum class TransportMode {
        None,
        Tcp,
        WebSocket
    };

    void appendIncomingData(const QByteArray &data);
    void processLine(const QByteArray &line);
    void processSky(const QJsonObject &sky);
    void processTpv(const QJsonObject &tpv);
    QGpsSatItem::Data satelliteFromJson(const QJsonObject &object) const;
    QGpsSatItem::QGnnsType gnssTypeFromJson(const QJsonObject &object) const;
    QUrl resolveWebSocketUrl(const QString &host, quint16 port) const;

#ifndef Q_OS_WASM
    QTcpSocket m_socket;
#endif
#ifdef XGPS_HAS_WEBSOCKETS
    QWebSocket m_webSocket;
#endif
    TransportMode m_transportMode = TransportMode::None;
    QByteArray m_buffer;
    QString m_host;
    quint16 m_port = 2947;
    QUrl m_wsUrl;

    QTimer m_demoTimer;
    int m_demoTick = 0;
};

#endif // QGPSDCLIENT_H
