#ifndef pqSHYXAIAssistantPanel_h
#define pqSHYXAIAssistantPanel_h

#include <QByteArray>
#include <QDockWidget>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPointer>
#include <QSet>

#include "pqSHYXCurlRequest.h"
#include "pqSHYXAIWebTools.h"

class QCheckBox;
class QComboBox;
class QEvent;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QToolButton;
class QWidget;
class pqSHYXAIChatView;
class pqSHYXAIMcpServer;

/** Text plus optional JPEGs from one external (MCP) tool call. */
struct pqSHYXAIExternalToolResult
{
  QString text;
  QList<QByteArray> jpegs;
};

/**
 * View-menu dock for SHYX AI Assistant: question / code / dialog editors,
 * Send, and OpenAI-compatible endpoint fields. The Run script button
 * (and agent run_code_script) execute the code box.
 */
class pqSHYXAIAssistantPanel : public QDockWidget
{
  Q_OBJECT
  typedef QDockWidget Superclass;

public:
  pqSHYXAIAssistantPanel(const QString& title, QWidget* parent = nullptr);
  pqSHYXAIAssistantPanel(QWidget* parent = nullptr);
  ~pqSHYXAIAssistantPanel() override;

  /** Dock created for this process, or nullptr before it exists. */
  static pqSHYXAIAssistantPanel* instance();

  /** Same tools as the in-panel agent. Screenshots come back as JPEG bytes
   *  and are not queued onto the chat. capture_screenshot is always available. */
  pqSHYXAIExternalToolResult runExternalTool(const QString& name, const QJsonObject& args);
  void noteMcpActivity(const QString& text);

  /** Live Base URL / key / Web checkbox. Also used for the MCP tools/list. */
  pqSHYXAIWebConfig webConfig() const;

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private Q_SLOTS:
  void onSendClicked();
  void onResetAllClicked();
  void onChatFinished();
  void onModelsFinished();
  void onStreamReadyRead(const QByteArray& bytes);
  void onCaptureScreenshot();
  void onRefreshModelsClicked();
  void onAddModelClicked();

private:
  void constructor();
  void setStatus(const QString& text);
  void loadClientSettings();
  void saveClientSettings() const;
  void runCodeScript();
  void sendChatRequest();
  QByteArray buildRequestJson(const QString& question, const QList<QByteArray>& jpegs) const;
  QByteArray buildAgentRequestJson() const;
  QString buildUserText(const QString& question) const;
  QImage captureActiveViewImage() const;
  void rebuildQuestionThumbs();
  void clearQuestionImages();
  void applyAssistantReply(const QList<QImage>& images = {});
  bool continueAgentIfNeeded(const QJsonObject& message);
  /** jpegSink non-null: external caller. Screenshots are appended there, and
   *  capture_screenshot ignores the RenderView checkbox. */
  QString runAgentTool(const QString& name, const QJsonObject& args, QList<QByteArray>* jpegSink = nullptr);
  QString executeCodeBoxForAgent(
    bool captureScreenshot, bool includePipeline, QList<QByteArray>* jpegSink = nullptr);
  void applyMcpServer();
  QString lastScriptOutput(const QJsonObject& args) const;
  bool attachRenderView() const;
  void postJson(const QByteArray& payload);
  void resetStreamState();
  void resetAllSessionState();
  void ingestStreamBytes(const QByteArray& bytes);
  void handleStreamEvent(const QJsonObject& obj);
  QJsonObject assembledAssistantMessage() const;
  void completeStreamReply();
  void noteStreamingToolCall(int index, const QString& name, const QJsonObject& args);
  void failRequest(const QString& err);
  void dropActiveReply();
  void finishStoppedUi();
  void stopChatRequest();
  void setSendBusy(bool busy);
  QString currentModel() const;
  QString reasoningEffort() const;
  bool thinkingEnabled() const;
  void applyReasoningFields(QJsonObject& root) const;
  void ensureModelItem(const QString& name, bool makeCurrent);
  void applyModelsReply(pqSHYXCurlRequest* reply);
  void dispatchMessages(const QJsonArray& messages);
  void beginSummary(const QJsonArray& messages, int prefixEnd, int foldedTurns);
  void onSummaryFinished();
  void noteCompressed();
  bool retryIfContextOverflow(const QString& err);
  void abortSummaryReply();
  void failOrCompress(const QString& err);

  QPlainTextEdit* QuestionEdit = nullptr;
  QHBoxLayout* QuestionThumbsLayout = nullptr;
  QList<QImage> QuestionImages;
  QPlainTextEdit* CodeEdit = nullptr;
  pqSHYXAIChatView* ChatView = nullptr;
  QLineEdit* EndpointEdit = nullptr;
  QComboBox* ModelCombo = nullptr;
  QComboBox* ReasoningCombo = nullptr;
  QLineEdit* ApiKeyEdit = nullptr;
  QCheckBox* RenderViewCheck = nullptr;
  QCheckBox* AgentModeCheck = nullptr;
  QCheckBox* WebCheck = nullptr;
  QCheckBox* McpEnableCheck = nullptr;
  QLineEdit* McpPortEdit = nullptr;
  QLineEdit* McpEndpointEdit = nullptr;
  pqSHYXAIMcpServer* McpServer = nullptr;
  QPushButton* SendButton = nullptr;
  QToolButton* RefreshModelsButton = nullptr;
  QLabel* StatusLabel = nullptr;
  QPointer<pqSHYXCurlRequest> ActiveReply;
  QPointer<pqSHYXCurlRequest> ModelsReply;
  QPointer<pqSHYXCurlRequest> SummaryReply;
  QJsonArray AgentMessages;
  QJsonArray PendingMessages;
  QString ContextSummary;
  int SummaryCoversTurns = 0;
  int HistoryTurnsAtSend = 0;
  int PendingPrefixEnd = 0;
  int PendingFoldedTurns = 0;
  bool SummaryUsedThisSend = false;
  bool ContextRetryUsed = false;
  QList<QByteArray> AgentFollowupJpegs;
  int AgentRound = 0;
  int AgentMaxRounds = 20;
  bool AgentOmitTools = false;
  QByteArray StreamBuf;
  QString StreamContent;
  QString StreamReasoning;
  QMap<int, QJsonObject> StreamToolCalls;
  QSet<int> StreamAnnouncedToolIndexes;
  QString StreamFinishReason;
  QString StreamError;
  bool StreamIsSse = false;
  bool RunningScript = false;
  bool UserStopped = false;
  /** Full script stdout from the last run_code_script, with "[MSG] " tags removed. */
  QString LastRunStdout;
  bool LastRunStdoutValid = false;
  bool SendBusy = false;
  QString ImePreedit;
};

#endif
