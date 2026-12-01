#ifndef pqSHYXAIMcpServer_h
#define pqSHYXAIMcpServer_h

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>

class QTcpSocket;

class QTcpServer;
class pqSHYXAIAssistantPanel;

/**
 * Localhost MCP (streamable HTTP) for the SHYX AI Assistant tools.
 * Listens on 127.0.0.1 (and ::1 when that bind succeeds). Tool calls run on
 * the GUI thread through pqSHYXAIAssistantPanel::runExternalTool.
 * POST JSON-RPC to /mcp. Stateless: no Mcp-Session-Id.
 */
class pqSHYXAIMcpServer : public QObject
{
  Q_OBJECT
  typedef QObject Superclass;

public:
  explicit pqSHYXAIMcpServer(pqSHYXAIAssistantPanel* panel);
  ~pqSHYXAIMcpServer() override;

  static pqSHYXAIMcpServer* instance();

  /** Bind preferredPort, then the next few ports if it is taken. */
  bool listen(quint16 preferredPort, QString* errorMessage);
  void stop();
  bool isListening() const;
  quint16 port() const;
  /** http://127.0.0.1:<port>/mcp while listening, otherwise empty. */
  QString endpoint() const;

private Q_SLOTS:
  void onNewConnection();

private:
  class Conn;
  struct HttpRequest;
  enum class ParseStatus
  {
    Incomplete,
    Ok,
    Bad
  };
  static ParseStatus parseHttp(const QByteArray& buf, HttpRequest* out, QString* error, int* consumed);
  void readConn(Conn* conn);
  void tryHandle(Conn* conn);
  void drain();
  void respond(Conn* conn, const HttpRequest& req);
  void finishConn(Conn* conn);
  void writeHttp(QTcpSocket* sock, int code, const QByteArray& contentType, const QByteArray& body);
  QJsonObject handleRpc(const QJsonObject& msg, bool* notification) const;

  class Private;
  Private* Internal = nullptr;

  Q_DISABLE_COPY(pqSHYXAIMcpServer)
};

#endif
