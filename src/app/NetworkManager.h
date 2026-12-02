#pragma once

#include <QNetworkAccessManager>

// The QNetworkAccessManager every QODE request goes through: it sends HTTP/1.1, never HTTP/2.
// Qt's HTTP/2 opens one connection, and on a dual-stack host it tries the IPv6 address only. Where a network hands
// out IPv6 addresses that go nowhere (seen November 2026), the connection never answers and the request hangs until its
// transfer timeout. HTTP/1.1 opens IPv4 and IPv6 connections side by side and uses the first that answers.
class NetworkManager : public QNetworkAccessManager
{
public:
    explicit NetworkManager(QObject *parent = nullptr) : QNetworkAccessManager(parent) {}

protected:
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *outgoingData = nullptr) override;
};
