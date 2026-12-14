#pragma once

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QUuid>

using Object = QJsonObject;
using Array = QJsonArray;

class Session {
    QProcess server;
    int serial = 0;
public:
    Session(QString root, bool readOnly = false)
    {
        QStringList args{"--mcp",root};
        if (readOnly)
            args << "--read-only";
        server.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        server.start(QCoreApplication::arguments().at(1),args);
        if (!server.waitForStarted() ||
            rpc("initialize",{{"protocolVersion","2025-11-25"}})["result"].toObject()["protocolVersion"] != "2025-11-25")
            qFatal("Failed to initialize MCP");
        server.write("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n");
    }
    ~Session()
    {
        server.closeWriteChannel();
        if (!server.waitForFinished(3000) || server.exitCode() != 0)
            qFatal("Server failed to stop on EOF");
    }
    Object rpc(QString method, Object params = {})
    {
        Object request{{"jsonrpc","2.0"},{"id",++serial},{"method",method},{"params",params}};
        server.write(QJsonDocument(request).toJson(QJsonDocument::Compact)+'\n');
        while (!server.canReadLine())
            if (!server.waitForReadyRead(3000))
                qFatal("Server did not respond to %s (request %d)",qPrintable(method),serial);
        auto response = QJsonDocument::fromJson(server.readLine()).object();
        if (response["id"] != serial)
            qFatal("Invalid protocol output");
        return response;
    }
    Object call(QString name, Object args = {}, bool expectError = false)
    {
        const auto response = rpc("tools/call",{{"name",name},{"arguments",args}});
        const auto result = response["result"].toObject();
        if (result.isEmpty() || result["isError"].toBool() != expectError)
            qFatal("%s",QJsonDocument(response).toJson().constData());
        const auto text = result["content"].toArray().first()["text"].toString();
        if (!expectError && QJsonDocument::fromJson(text.toUtf8()).object() != result["structuredContent"].toObject())
            qFatal("The JSON text fallback differs from the structured result");
        return result["structuredContent"].toObject();
    }
    Object preview(QString name, Object args)
    {
        const auto result = call(name,args);
        if (!result.contains("preview_token") || !result["file_changes"].toArray().isEmpty())
            qFatal("Expected a catalog-only preview");
        args["preview_token"] = result["preview_token"];
        args["request_id"] = QUuid::createUuid().toString();
        return args;
    }
};
