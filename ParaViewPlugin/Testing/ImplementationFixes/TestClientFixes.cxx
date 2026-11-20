#include "AIAssistant/pqSHYXProxyNames.h"
#include "Recovery/pqSHYXAtomicFile.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <vtkNew.h>
#include <vtkInitializationHelper.h>
#include <vtkProcessModule.h>
#include <vtkSMPropertyIterator.h>
#include <vtkSMProxy.h>
#include <vtkSMSession.h>
#include <vtkSMSessionProxyManager.h>

#include <iostream>

namespace
{
class BrokenInput : public QIODevice
{
public:
  BrokenInput() { this->open(QIODevice::ReadOnly); }
  bool isSequential() const override { return true; }
  bool atEnd() const override { return false; }
protected:
  qint64 readData(char*, qint64) override { this->setErrorString("injected read failure"); return -1; }
  qint64 writeData(const char*, qint64) override { return -1; }
};

QByteArray contents(const QString& path)
{
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool check(bool condition, const char* message)
{
  if (!condition) std::cerr << message << '\n';
  return condition;
}
}

int main(int argc, char** argv)
{
  QCoreApplication app(argc, argv);
  char disableRegistry[] = "--dr";
  char* pvArgs[] = { argv[0], disableRegistry, nullptr };
  if (!vtkInitializationHelper::Initialize(2, pvArgs, vtkProcessModule::PROCESS_CLIENT)) return 1;
  struct ProcessCleanup
  {
    ~ProcessCleanup() { vtkInitializationHelper::Finalize(); }
  } processCleanup;
  QTemporaryDir directory;
  const QString checkpoint = directory.filePath("checkpoint.pvsm");
  const QByteArray oldState("<ServerManagerState old='1'/>");
  QBuffer initial;
  initial.setData(oldState);
  initial.open(QIODevice::ReadOnly);
  if (!check(pqSHYXAtomicFile::replaceFrom(initial, checkpoint), "initial checkpoint failed")) return 1;
  BrokenInput broken;
  if (!check(!pqSHYXAtomicFile::replaceFrom(broken, checkpoint), "read failure accepted") ||
      !check(contents(checkpoint) == oldState, "failed copy destroyed the previous checkpoint")) return 1;
  QBuffer replacement;
  const QByteArray completeState = QByteArray("<state>") + QByteArray(200000, 'x') + "</state>";
  replacement.setData(completeState);
  replacement.open(QIODevice::ReadOnly);
  if (!check(pqSHYXAtomicFile::replaceFrom(replacement, checkpoint), "replacement failed") ||
      !check(contents(checkpoint) == completeState, "replacement truncated state")) return 1;
  QBuffer missingParent;
  missingParent.setData(oldState);
  missingParent.open(QIODevice::ReadOnly);
  if (!check(!pqSHYXAtomicFile::replaceFrom(missingParent, directory.filePath("missing/checkpoint.pvsm")),
             "invalid destination accepted") ||
      !check(contents(checkpoint) == completeState, "unrelated failure modified checkpoint")) return 1;

  vtkNew<vtkSMSession> session;
  auto* pxm = session->GetSessionProxyManager();
  const char* xml = R"SMXML(<ServerManagerConfiguration><ProxyGroup name="sources">
    <Proxy name="SHYXBindingProbe" label="SHYX Binding (probe)">
      <StringVectorProperty name="VelocityArrayName" label="Velocity Array" number_of_elements="1" default_values="Velocity"/>
      <DoubleVectorProperty name="ScaleSM" label="2-D Scale (%)" number_of_elements="1" default_values="1"/>
    </Proxy></ProxyGroup></ServerManagerConfiguration>)SMXML";
  if (!check(pxm->LoadConfigurationXML(xml), "proxy XML failed to load")) return 1;
  vtkSMProxy* proxy = pxm->GetPrototypeProxy("sources", "SHYXBindingProbe");
  if (!check(proxy != nullptr, "proxy prototype missing") ||
      !check(pqSHYXProxyNames::constructor(proxy) == "SHYXBindingprobe", "wrong Python constructor")) return 1;
  vtkNew<vtkSMPropertyIterator> iterator;
  iterator->SetProxy(proxy);
  int found = 0;
  for (iterator->Begin(); !iterator->IsAtEnd(); iterator->Next())
  {
    const QString key = QString::fromUtf8(iterator->GetKey());
    if (key == "VelocityArrayName")
    {
      if (!check(pqSHYXProxyNames::property(iterator) == "VelocityArray", "wrong velocity Python property")) return 1;
      ++found;
    }
    if (key == "ScaleSM")
    {
      if (!check(pqSHYXProxyNames::property(iterator) == "a2DScale", "wrong leading-digit Python property")) return 1;
      ++found;
    }
  }
  if (!check(found == 2, "property fixture incomplete") ||
      !check(pqSHYXProxyNames::displayName("SHYXGraphRepresentation") == "Graph", "Graph catalog missing") ||
      !check(pqSHYXProxyNames::isDisplayProperty("GR_ShowVertex"), "Graph inspect prefix missing") ||
      !check(!pqSHYXProxyNames::isDisplayProperty("Center"), "ordinary property treated as Display")) return 1;
  std::cout << "PASS atomic checkpoint failure/replacement and Python/Graph proxy names\n";
  return 0;
}
