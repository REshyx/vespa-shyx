#ifndef pqSHYXAIWebTools_h
#define pqSHYXAIWebTools_h

#include <QJsonObject>
#include <QString>

/**
 * DeepSeek Search / Fetch for the SHYX AI Assistant. The tools are offered only
 * when Web is enabled in API / options; they reuse the chat Base URL and API key.
 * The calls block the calling thread until the reply arrives (the agent tool
 * loop is synchronous), with a hard curl timeout.
 */
struct pqSHYXAIWebConfig
{
  bool enabled = false;
  QString endpoint;
  QString apiKey;
};

namespace pqSHYXAIWebTools
{
/** Chat Base URL -> https://api.deepseek.com/v1/tools/<leaf>. Empty when the
 *  Base URL is empty or is a full chat completions URL that cannot be reduced. */
QString toolsUrl(const QString& endpoint, const QString& leaf);

/** web_search(query, count): formatted results, or an "Error:" / disabled note. */
QString search(const pqSHYXAIWebConfig& web, const QJsonObject& args);

/** open_url(url, max_chars): page title and Markdown text, or a failure note. */
QString openUrl(const pqSHYXAIWebConfig& web, const QJsonObject& args);
}

#endif
