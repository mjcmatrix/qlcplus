/*
  Q Light Controller Plus
  functionmanager.cpp

  Copyright (c) Massimo Callegari

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

      http://www.apache.org/licenses/LICENSE-2.0.txt

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.
*/

#include <QQmlContext>
#include <QQmlEngine>
#include <QDebug>
#include <algorithm>

#include "audioplugincache.h"
#include "collectioneditor.h"
#include "functionmanager.h"
#include "rgbmatrixeditor.h"
#include "treemodelitem.h"
#include "chasereditor.h"
#include "scripteditor.h"
#include "sceneeditor.h"
#include "audioeditor.h"
#include "videoeditor.h"
#include "collection.h"
#include "efxeditor.h"
#include "treemodel.h"
#include "rgbmatrix.h"
#include "function.h"
#include "sequence.h"
#include "scriptwrapper.h"
#include "chaser.h"
#include "scene.h"
#include "audio.h"
#include "video.h"
#include "show.h"
#include "efx.h"
#include "app.h"

#include "tardis.h"
#include "doc.h"

FunctionManager::FunctionManager(QQuickView *view, Doc *doc, QObject *parent)
    : QObject(parent)
    , m_view(view)
    , m_doc(doc)
    , m_previewEnabled(false)
    , m_scenePreviewEnabled(false)
    , m_rangeAnchorID(Function::invalidId())
    , m_filter(0)
    , m_searchFilter(QString())
{
    m_sceneCount = m_chaserCount = m_sequenceCount = m_efxCount = 0;
    m_collectionCount = m_rgbMatrixCount = m_scriptCount = 0;
    m_showCount = m_audioCount = m_videoCount = 0;

    m_currentEditor = nullptr;
    m_sceneEditor = nullptr;

    m_view->rootContext()->setContextProperty("functionManager", this);
    qmlRegisterUncreatableType<Collection>("org.qlcplus.classes", 1, 0, "Collection", "Can't create a Collection");
    qmlRegisterUncreatableType<Chaser>("org.qlcplus.classes", 1, 0, "Chaser", "Can't create a Chaser");
    qmlRegisterUncreatableType<RGBMatrix>("org.qlcplus.classes", 1, 0, "RGBMatrix", "Can't create a RGBMatrix");
    qmlRegisterUncreatableType<EFX>("org.qlcplus.classes", 1, 0, "EFX", "Can't create an EFX");

    // register SceneValue to perform QVariant comparisons
    qRegisterMetaType<SceneValue>();

    m_functionTree = new TreeModel(this);
    QQmlEngine::setObjectOwnership(m_functionTree, QQmlEngine::CppOwnership);
    QStringList treeColumns;
    treeColumns << "classRef" << "type";
    m_functionTree->setColumnNames(treeColumns);
    m_functionTree->enableSorting(true);

    connect(m_doc, SIGNAL(clearing()), this, SLOT(slotDocClearing()));
    connect(m_doc, SIGNAL(loaded()), this, SLOT(slotDocLoaded()));
    connect(m_doc, SIGNAL(functionAdded(quint32)), this, SLOT(slotFunctionAdded(quint32)));
}


FunctionManager::~FunctionManager()
{
    m_view->rootContext()->setContextProperty("functionManager", nullptr);
}

quint32 FunctionManager::startupFunctionID() const
{
    return m_doc->startupFunction();
}

void FunctionManager::setStartupFunctionID(quint32 fid)
{
    Tardis::instance()->enqueueAction(Tardis::FunctionSetAutostart, fid, m_doc->startupFunction(),
                                      fid == m_doc->startupFunction() ? Function::invalidId() : fid);

    if (fid == m_doc->startupFunction())
        m_doc->setStartupFunction(Function::invalidId());
    else
        m_doc->setStartupFunction(fid);

    m_doc->setModified();

    emit startupFunctionIDChanged();
}

QVariant FunctionManager::functionsList()
{
    return QVariant::fromValue(m_functionTree);
}

quint32 FunctionManager::nextFunctionId() const
{
    return m_doc->nextFunctionID();
}

QVariantList FunctionManager::usageList(quint32 fid)
{
    QVariantList list;
    QList<quint32> funcUsageList = m_doc->getUsage(fid);

    for (int i = 0; i < funcUsageList.count(); i+=2)
    {
        Function *f = m_doc->function(funcUsageList.at(i));
        if (f == nullptr)
            continue;

        QVariantMap funcMap;
        funcMap.insert("classRef", QVariant::fromValue(f));
        funcMap.insert("label", QString("%1 (@ %2)").arg(f->name()).arg(funcUsageList.at(i + 1)));
        list.append(funcMap);
    }

    if (list.isEmpty())
    {
        QVariantMap noneMap;
        noneMap.insert("label", tr("<None>"));
        list.append(noneMap);
    }

    return list;
}

QVariantList FunctionManager::selectedFunctionsID()
{
    return m_selectedIDList;
}

QStringList FunctionManager::selectedItemNames()
{
    QStringList names;

    for (QVariant &fID : m_selectedIDList)
    {
        Function *f = m_doc->function(fID.toInt());
        if (f == nullptr)
            continue;
        names.append(f->name());
    }
    for (QString &path : m_selectedFolderList)
    {
        QStringList tokens = path.split(TreeModel::separator());
        names.append(tokens.last());
    }

    return names;
}

void FunctionManager::setFunctionFilter(quint32 filter, bool enable)
{
    if (enable)
        m_filter |= filter;
    else
        m_filter &= ~filter;

    m_selectedFolderList.clear();
    m_selectedIDList.clear();

    updateFunctionsTree();
    emit selectedFunctionCountChanged(m_selectedIDList.count());
}

int FunctionManager::functionsFilter() const
{
    return (int)m_filter;
}

QString FunctionManager::searchFilter() const
{
    return m_searchFilter;
}

void FunctionManager::setSearchFilter(QString searchFilter)
{
    if (m_searchFilter == searchFilter)
        return;

    int currLen = m_searchFilter.length();

    m_searchFilter = searchFilter;

    if (searchFilter.length() >= SEARCH_MIN_CHARS ||
        (currLen >= SEARCH_MIN_CHARS && searchFilter.length() < SEARCH_MIN_CHARS))
            updateFunctionsTree();

    emit searchFilterChanged();
}

quint32 FunctionManager::addFunctiontoDoc(Function *func, QString name, bool select)
{
    if (func == nullptr)
        return Function::invalidId();

    func->setName(QString("%1 %2").arg(name).arg(m_doc->nextFunctionID()));
    QString insertPath = currentInsertPath();
    func->setPath(insertPath);

    if (m_doc->addFunction(func) == true)
    {
        QQmlEngine::setObjectOwnership(func, QQmlEngine::CppOwnership);

        if (select)
        {
            // the new Function replaces the current selection, as the tree shows
            selectFunctionID(Function::invalidId(), false);

            TreeModel *model = nullptr;
            QString folderPath;
            TreeModelItem *item = findFunctionItem(func, &model, &folderPath);
            if (item != nullptr)
                model->setItemRoleData(item, 1, TreeModel::IsSelectedRole);
            m_selectedIDList.append(QVariant(func->id()));
            emit selectedFunctionCountChanged(m_selectedIDList.count());
        }

        Tardis::instance()->enqueueAction(Tardis::FunctionCreate, func->id(), QVariant(),
                                          Tardis::instance()->actionToByteArray(Tardis::FunctionCreate, func->id()));

        return func->id();
    }
    else
        delete func;

    return Function::invalidId();
}

quint32 FunctionManager::createFunction(int type, QVariantList fixturesList)
{
    Function* f = nullptr;
    QString name;

    switch(type)
    {
        case Function::SceneType:
        {
            f = new Scene(m_doc);
            name = tr("New Scene");
            if (fixturesList.count())
            {
                Scene *scene = qobject_cast<Scene *>(f);
                for (QVariant &fixtureID : fixturesList)
                    scene->addFixture(fixtureID.toUInt());
            }
        }
        break;
        case Function::ChaserType:
        {
            f = new Chaser(m_doc);
            name = tr("New Chaser");
            if (f != nullptr)
            {
                /* give the Chaser a meaningful common duration, to avoid
                 * that awful effect of playing steps with 0 duration */
                Chaser *chaser = qobject_cast<Chaser*>(f);
                chaser->setDuration(1000);
            }
        }
        break;
        case Function::SequenceType:
        {
            /* a Sequence depends on a Scene, so let's create
             * a new hidden Scene first */
            Scene *scene = new Scene(m_doc);
            scene->setVisible(false);

            if (m_doc->addFunction(scene) == true)
            {
                if (fixturesList.count())
                {
                    for (QVariant &fixtureID : fixturesList)
                    {
                        Fixture *fixture = m_doc->fixture(fixtureID.toUInt());
                        if (fixture == nullptr)
                            continue;

                        scene->addFixture(fixture->id());
                    }
                }

                Tardis::instance()->enqueueAction(Tardis::FunctionCreate, scene->id(), QVariant(),
                                                  Tardis::instance()->actionToByteArray(Tardis::FunctionCreate, scene->id()));

                f = new Sequence(m_doc);
                name = tr("New Sequence");
                Sequence *sequence = qobject_cast<Sequence *>(f);
                sequence->setBoundSceneID(scene->id());
            }
            else
                delete scene;
        }
        break;
        case Function::EFXType:
        {
            f = new EFX(m_doc);
            name = tr("New EFX");
            if (fixturesList.count())
            {
                EFX *efx = qobject_cast<EFX *>(f);
                for (QVariant &fixtureID : fixturesList)
                {
                    Fixture *fixture = m_doc->fixture(fixtureID.toUInt());
                    if (fixture == nullptr)
                        continue;

                    for (int headIdx = 0; headIdx < fixture->heads(); headIdx++)
                        efx->addFixture(fixture->id(), headIdx);
                }
            }
        }
        break;
        case Function::CollectionType:
        {
            f = new Collection(m_doc);
            name = tr("New Collection");
        }
        break;
        case Function::RGBMatrixType:
        {
            f = new RGBMatrix(m_doc);
            name = tr("New RGB Matrix");
            // set the default group here, so that it is part of the creation action
            if (m_doc->fixtureGroups().count())
                qobject_cast<RGBMatrix *>(f)->setFixtureGroup(m_doc->fixtureGroups().first()->id());
        }
        break;
        case Function::ScriptType:
        {
            f = new Script(m_doc);
            name = tr("New Script");
        }
        break;
        case Function::ShowType:
        {
            f = new Show(m_doc);
            name = tr("New Show");
        }
        break;
        default:
        break;
    }

    return addFunctiontoDoc(f, name, true);
}

quint32 FunctionManager::createCollectionFromSelection()
{
    if (m_selectedIDList.isEmpty())
        return Function::invalidId();

    Collection *collection = new Collection(m_doc);
    for (QVariant &fID : m_selectedIDList)
        collection->addFunction(fID.toUInt());


    return addFunctiontoDoc(collection, tr("New Collection"), true);
}

quint32 FunctionManager::createChaserFromSelection()
{
    if (m_selectedIDList.isEmpty())
        return Function::invalidId();

    Chaser *chaser = new Chaser(m_doc);
    chaser->setDuration(1000);
    for (QVariant &fID : m_selectedIDList)
    {
        ChaserStep chs;
        chs.fid = fID.toUInt();
        chaser->addStep(chs);
    }


    return addFunctiontoDoc(chaser, tr("New Chaser"), true);
}

bool FunctionManager::createFolderFromSelection(QString folderName)
{
    if (m_selectedIDList.isEmpty() && m_selectedFolderList.isEmpty())
        return false;

    QString basePath = currentInsertPath();
    basePath.replace("/", TreeModel::separator());

    QString compPath = basePath.isEmpty() ? folderName
                        : QString("%1%2%3").arg(basePath).arg(TreeModel::separator()).arg(folderName);

    if (createFolder(folderName) == false)
        return false;

    moveFunctions(compPath);

    return true;
}

quint32 FunctionManager::createAudioVideoFunction(int type, QStringList fileList)
{
    Function* f = nullptr;
    QString name;

    switch(type)
    {
        case Function::AudioType:
        {
            name = tr("New Audio");

            if (fileList.isEmpty())
            {
                f = new Audio(m_doc);
            }
            else
            {
                quint32 lastFuncID = Function::invalidId();
                for (QString filePath : fileList)
                {
                    if (filePath.startsWith("file:"))
                        filePath = QUrl(filePath).toLocalFile();

                    f = new Audio(m_doc);
                    lastFuncID = addFunctiontoDoc(f, name, fileList.count() == 1 ? true : false);
                    if (lastFuncID != Function::invalidId())
                    {
                        Audio *audio = qobject_cast<Audio *>(f);
                        Tardis::instance()->enqueueAction(Tardis::AudioSetSource, audio->id(), QString(), filePath);
                        audio->setSourceFileName(filePath);
                    }
                }
                return lastFuncID;
            }
        }
        break;
        case Function::VideoType:
        {
            name = tr("New Video");

            if (fileList.isEmpty())
            {
                f = new Video(m_doc);
            }
            else
            {
                quint32 lastFuncID = Function::invalidId();
                for (QString filePath : fileList)
                {
                    if (filePath.startsWith("file:"))
                        filePath = QUrl(filePath).toLocalFile();

                    f = new Video(m_doc);
                    lastFuncID = addFunctiontoDoc(f, name, fileList.count() == 1 ? true : false);
                    if (lastFuncID != Function::invalidId())
                    {
                        Video *video = qobject_cast<Video *>(f);
                        Tardis::instance()->enqueueAction(Tardis::VideoSetSource, video->id(), QString(), filePath);
                        video->setSourceUrl(filePath);
                    }
                }
                return lastFuncID;
            }
        }
        break;
    }

    return addFunctiontoDoc(f, name, true);
}

Function *FunctionManager::getFunction(quint32 id)
{
    return m_doc->function(id);
}

QString FunctionManager::functionIcon(int type)
{
    switch (type)
    {
        case Function::SceneType: return "qrc:/scene.svg";
        case Function::ChaserType: return "qrc:/chaser.svg";
        case Function::SequenceType: return "qrc:/sequence.svg";
        case Function::EFXType: return "qrc:/efx.svg";
        case Function::CollectionType: return "qrc:/collection.svg";
        case Function::ScriptType: return "qrc:/script.svg";
        case Function::RGBMatrixType: return "qrc:/rgbmatrix.svg";
        case Function::ShowType: return "qrc:/showmanager.svg";
        case Function::AudioType: return "qrc:/audio.svg";
        case Function::VideoType: return "qrc:/video.svg";
    }

    return "";
}

QString FunctionManager::functionPath(quint32 id)
{
    Function *f = m_doc->function(id);
    if (f == nullptr)
        return "";

    return f->path(true);
}

QString FunctionManager::currentInsertPath() const
{
    QStringList paths;

    for (const QString &folderPath : m_selectedFolderList)
    {
        QString path = folderPath;
        path.replace(TreeModel::separator(), "/");
        paths.append(path);
    }

    for (const QVariant &fID : m_selectedIDList)
    {
        Function *f = m_doc->function(fID.toUInt());
        if (f != nullptr)
            paths.append(f->path(true));
    }

    if (paths.isEmpty())
        return QString();

    // The insert path is the deepest folder common to the whole selection:
    // a selected folder contributes its own path (new items go inside it),
    // while a selected function contributes its parent folder's path.
    QStringList commonTokens = paths.first().split("/", Qt::SkipEmptyParts);

    for (int i = 1; i < paths.count() && !commonTokens.isEmpty(); i++)
    {
        QStringList tokens = paths.at(i).split("/", Qt::SkipEmptyParts);
        int matched = 0;
        while (matched < commonTokens.count() && matched < tokens.count() &&
               commonTokens.at(matched).compare(tokens.at(matched), Qt::CaseInsensitive) == 0)
            matched++;
        commonTokens = commonTokens.mid(0, matched);
    }

    return commonTokens.join("/");
}

QString FunctionManager::uniqueFunctionName(const QString &baseName) const
{
    QString candidate = baseName;
    int suffix = 2;

    while (m_doc->functionByName(candidate) != nullptr)
    {
        candidate = QString("%1 %2").arg(baseName).arg(suffix);
        suffix++;
    }

    return candidate;
}

void FunctionManager::clearTree()
{
    setPreviewEnabled(false);
    m_selectedIDList.clear();
    m_selectedFolderList.clear();
    m_emptyFolderList.clear();
    m_functionTree->clear();
}

bool FunctionManager::previewEnabled() const
{
    return m_previewEnabled;
}

void FunctionManager::setPreviewEnabled(bool enable)
{
    if (m_currentEditor != nullptr)
    {
        m_currentEditor->setPreviewEnabled(enable);
    }
    else
    {
        for (QVariant &fID : m_selectedIDList)
        {
            Function *f = m_doc->function(fID.toUInt());
            if (f != nullptr)
            {
                if (enable == false)
                {
                    Tardis::instance()->enqueueAction(Tardis::FunctionStop, f->id(), true, false);
                    f->stop(FunctionParent::master());
                }
                else
                {
                    Tardis::instance()->enqueueAction(Tardis::FunctionStart, f->id(), false, true);
                    f->start(m_doc->masterTimer(), FunctionParent::master());
                }
            }
        }
    }

    m_previewEnabled = enable;
    emit previewEnabledChanged();
}

bool FunctionManager::scenePreviewEnabled() const
{
    return m_scenePreviewEnabled;
}

void FunctionManager::setScenePreviewEnabled(bool enable)
{
    if (m_scenePreviewEnabled == enable)
        return;

    m_scenePreviewEnabled = enable;

    // the live preview works by running the edited Scene (or the Sequence
    // bound Scene): once running, channel edits are written to the output
    // by setChannelValue
    Scene *scene = nullptr;

    if (m_currentEditor != nullptr)
    {
        if (m_currentEditor->functionType() == Function::SceneType)
        {
            scene = qobject_cast<Scene *>(m_doc->function(m_currentEditor->functionID()));
        }
        else if (m_currentEditor->functionType() == Function::SequenceType)
        {
            Sequence *sequence = qobject_cast<Sequence *>(m_doc->function(m_currentEditor->functionID()));
            if (sequence != nullptr)
                scene = qobject_cast<Scene *>(m_doc->function(sequence->boundSceneID()));
        }
    }

    if (scene != nullptr)
    {
        if (enable)
        {
            Tardis::instance()->enqueueAction(Tardis::FunctionStart, scene->id(), false, true);
            scene->start(m_doc->masterTimer(), FunctionParent::master());
        }
        else
        {
            Tardis::instance()->enqueueAction(Tardis::FunctionStop, scene->id(), true, false);
            scene->stop(FunctionParent::master());
        }
    }

    emit scenePreviewEnabledChanged();
}

void FunctionManager::selectFunctionID(quint32 fID, bool multiSelection)
{
    if (fID == Function::invalidId())
        m_functionTree->setSingleSelection(nullptr);

    // a multiple selection of a Function already selected deselects it
    if (multiSelection && fID != Function::invalidId() && m_selectedIDList.contains(QVariant(fID)))
    {
        m_selectedIDList.removeAll(QVariant(fID));

        Function *f = m_doc->function(fID);
        if (m_previewEnabled == true && f != nullptr)
        {
            Tardis::instance()->enqueueAction(Tardis::FunctionStop, f->id(), true, false);
            f->stop(FunctionParent::master());
        }

        emit selectedFunctionCountChanged(m_selectedIDList.count());
        emit itemClicked(App::FunctionDragItem);
        return;
    }

    qDebug() << "Selected function:" << fID << multiSelection;

    if (multiSelection == false)
    {
        // stop selected Function(s) that are running
        for (QVariant &funcID : m_selectedIDList)
        {
            if (m_previewEnabled == true)
            {
                Function *f = m_doc->function(funcID.toUInt());
                if (f != nullptr)
                {
                    Tardis::instance()->enqueueAction(Tardis::FunctionStop, f->id(), true, false);
                    f->stop(FunctionParent::master());
                }
            }
        }
        m_selectedIDList.clear();
        m_selectedFolderList.clear();
        emit selectedFolderCountChanged(0);
    }

    // if preview is requested, start this Function here
    if (m_previewEnabled == true)
    {
        Function *f = m_doc->function(fID);
        if (f != nullptr)
        {
            Tardis::instance()->enqueueAction(Tardis::FunctionStart, f->id(), false, true);
            f->start(m_doc->masterTimer(), FunctionParent::master());
        }
    }
    if (fID != Function::invalidId())
        m_selectedIDList.append(QVariant(fID));

    m_rangeAnchorID = fID;
    m_rangeAnchorFolder.clear();

    emit selectedFunctionCountChanged(m_selectedIDList.count());
    emit itemClicked(App::FunctionDragItem);
}

struct VisibleTreeRow
{
    quint32 id;
    QString folderPath;
    TreeModel *model;
    TreeModelItem *item;
};

/** Flatten the items a user sees in the tree, in display order */
static void collectVisibleRows(TreeModel *model, const QString &basePath, QList<VisibleTreeRow> &rows)
{
    const QList<TreeModelItem *> items = model->items();
    for (TreeModelItem *item : items)
    {
        QVariantList data = item->data();
        Function *func = data.isEmpty() ? nullptr : data.at(0).value<Function *>();
        if (func != nullptr)
        {
            rows.append({func->id(), QString(), model, item});
            continue;
        }

        QString name = item->path().isEmpty() ? item->label() : item->path();
        QString path = basePath.isEmpty() ? name : basePath + TreeModel::separator() + name;
        rows.append({Function::invalidId(), path, model, item});

        if (item->hasChildren() && (item->flags() & TreeModel::Expanded))
            collectVisibleRows(item->children(), path, rows);
    }
}

void FunctionManager::selectRange(quint32 fID, QString folderPath, bool additive)
{
    const bool toFunction = fID != Function::invalidId();
    const bool hasAnchor = m_rangeAnchorID != Function::invalidId() || !m_rangeAnchorFolder.isEmpty();

    if (!toFunction && folderPath.isEmpty())
        return;

    // nothing to extend from: behave as a plain click
    if (!hasAnchor)
    {
        if (toFunction)
            selectFunctionID(fID, additive);
        else
            selectFolder(folderPath, additive);
        return;
    }

    QList<VisibleTreeRow> rows;
    collectVisibleRows(m_functionTree, QString(), rows);

    auto isRow = [](const VisibleTreeRow &r, quint32 id, const QString &path)
    {
        return id != Function::invalidId() ? r.id == id : (r.id == Function::invalidId() && r.folderPath == path);
    };

    int anchorIdx = -1, targetIdx = -1;
    for (int i = 0; i < rows.count(); i++)
    {
        if (anchorIdx == -1 && isRow(rows.at(i), m_rangeAnchorID, m_rangeAnchorFolder))
            anchorIdx = i;
        if (targetIdx == -1 && isRow(rows.at(i), fID, folderPath))
            targetIdx = i;
    }

    // the anchor is gone or hidden (e.g. its folder was collapsed)
    if (anchorIdx == -1 || targetIdx == -1)
    {
        if (toFunction)
            selectFunctionID(fID, additive);
        else
            selectFolder(folderPath, additive);
        return;
    }

    if (!additive)
    {
        // same as a plain click: stop any previewed Function and start over
        const quint32 anchorID = m_rangeAnchorID;
        const QString anchorFolder = m_rangeAnchorFolder;
        selectFunctionID(Function::invalidId(), false);
        m_rangeAnchorID = anchorID;
        m_rangeAnchorFolder = anchorFolder;
    }

    const int first = qMin(anchorIdx, targetIdx);
    const int last = qMax(anchorIdx, targetIdx);

    for (int i = first; i <= last; i++)
    {
        const VisibleTreeRow &row = rows.at(i);

        if (row.id != Function::invalidId())
        {
            if (m_selectedIDList.contains(QVariant(row.id)))
                continue;

            m_selectedIDList.append(QVariant(row.id));
            Function *f = m_doc->function(row.id);
            if (m_previewEnabled && f != nullptr)
            {
                Tardis::instance()->enqueueAction(Tardis::FunctionStart, f->id(), false, true);
                f->start(m_doc->masterTimer(), FunctionParent::master());
            }
        }
        else
        {
            if (m_selectedFolderList.contains(row.folderPath))
                continue;
            m_selectedFolderList.append(row.folderPath);
        }
        // 2: select without deselecting the rest of the tree
        row.model->setItemRoleData(row.item, 2, TreeModel::IsSelectedRole);
    }

    emit selectedFunctionCountChanged(m_selectedIDList.count());
    emit selectedFolderCountChanged(m_selectedFolderList.count());
    emit itemClicked(toFunction ? App::FunctionDragItem : App::FolderDragItem);
}

QString FunctionManager::getEditorResource(int funcID)
{
    Function *f = m_doc->function((quint32)funcID);
    if (f == nullptr)
        return "qrc:/FunctionManager.qml";

    switch(f->type())
    {
        case Function::SceneType: return "qrc:/SceneEditor.qml";
        case Function::ChaserType: return "qrc:/ChaserEditor.qml";
        case Function::SequenceType: return "qrc:/SequenceEditor.qml";
        case Function::EFXType: return "qrc:/EFXEditor.qml";
        case Function::CollectionType: return "qrc:/CollectionEditor.qml";
        case Function::RGBMatrixType: return "qrc:/RGBMatrixEditor.qml";
        case Function::ShowType: return "qrc:/ShowManager.qml";
        case Function::ScriptType: return "qrc:/ScriptEditor.qml";
        case Function::AudioType: return "qrc:/AudioEditor.qml";
        case Function::VideoType: return "qrc:/VideoEditor.qml";
        default: return ""; break;
    }
}

void FunctionManager::setEditorFunction(quint32 fID, bool requestUI, bool back)
{
    int previousID = -1;

    // make sure the live preview is stopped when leaving the editor
    if (m_scenePreviewEnabled)
        setScenePreviewEnabled(false);

    // reset all the editor functions
    if (m_currentEditor != nullptr)
    {
        if (m_currentEditor->functionID() == fID && !back)
            return;

        if (!back)
            previousID = m_currentEditor->functionID();

        delete m_currentEditor;
        m_currentEditor = nullptr;
    }
    if (m_sceneEditor != nullptr)
    {
        if (m_sceneEditor->functionID() == fID && !back)
            return;

        delete m_sceneEditor;
        m_sceneEditor = nullptr;
    }

    if ((int)fID == -1)
    {
        m_editorFunctionPath.clear();
        emit isEditingChanged(false);

        if (requestUI == true)
        {
            QQuickItem *rightPanel = qobject_cast<QQuickItem*>(m_view->rootObject()->findChild<QObject *>("funcRightPanel"));
            if (rightPanel != nullptr)
                QMetaObject::invokeMethod(rightPanel, "requestEditor", Q_ARG(QVariant, -1), Q_ARG(QVariant, 0));
        }
        return;
    }

    Function *f = m_doc->function(fID);
    if (f == nullptr)
        return;
    m_editorFunctionPath = f->path(true).replace("/", TreeModel::separator());

    switch(f->type())
    {
        case Function::SceneType:
        {
            m_currentEditor = new SceneEditor(m_view, m_doc, this);
        }
        break;
        case Function::ChaserType:
        {
             m_currentEditor = new ChaserEditor(m_view, m_doc, this);
        }
        break;
        case Function::SequenceType:
        {
            Sequence *sequence = qobject_cast<Sequence *>(f);
            m_sceneEditor = new SceneEditor(m_view, m_doc, this);
            m_sceneEditor->setFunctionID(sequence->boundSceneID());
            m_currentEditor = new ChaserEditor(m_view, m_doc, this);
        }
        break;
        case Function::EFXType:
        {
            m_currentEditor = new EFXEditor(m_view, m_doc, this);
        }
        break;
        case Function::CollectionType:
        {
            m_currentEditor = new CollectionEditor(m_view, m_doc, this);
        }
        break;
        case Function::RGBMatrixType:
        {
            m_currentEditor = new RGBMatrixEditor(m_view, m_doc, this);
        }
        break;
        case Function::ScriptType:
        {
             m_currentEditor = new ScriptEditor(m_view, m_doc, this);
        }
        break;
        case Function::AudioType:
        {
            m_currentEditor = new AudioEditor(m_view, m_doc, this);
        }
        break;
        case Function::VideoType:
        {
            m_currentEditor = new VideoEditor(m_view, m_doc, this);
        }
        break;
        case Function::ShowType:
            // a Show is edited by the Show Manager
        break;
        default:
        {
            qDebug() << "Requested function type" << f->type() << "doesn't have a dedicated Function editor";
        }
        break;
    }

    if (m_currentEditor != nullptr)
    {
        m_currentEditor->setFunctionID(fID);
        m_currentEditor->setPreviousID(previousID);
        m_currentEditor->setPreviewEnabled(m_previewEnabled);
    }

    if (requestUI == true)
    {
        QQuickItem *rightPanel = qobject_cast<QQuickItem*>(m_view->rootObject()->findChild<QObject *>("funcRightPanel"));
        if (rightPanel != nullptr)
        {
            QMetaObject::invokeMethod(rightPanel, "requestEditor",
                Q_ARG(QVariant, f->id()), Q_ARG(QVariant, f->type()));
        }
    }

    emit isEditingChanged(true);
}

static void collectExpandedPaths(TreeModel *model, const QString &parentPath, QStringList &paths)
{
    if (model == nullptr)
        return;

    const QChar sep = TreeModel::separator();
    for (TreeModelItem *item : model->items())
    {
        if (item == nullptr)
            continue;

        QString itemPath = item->path();
        if (itemPath.isEmpty())
            itemPath = item->label();

        QString fullPath = parentPath.isEmpty() ? itemPath : parentPath + sep + itemPath;

        if ((item->flags() & TreeModel::Expanded) && !fullPath.isEmpty())
            paths.append(fullPath);

        if (item->hasChildren())
            collectExpandedPaths(item->children(), fullPath, paths);
    }
}

void FunctionManager::storeExpandedPaths()
{
    m_expandedPaths.clear();
    collectExpandedPaths(m_functionTree, QString(), m_expandedPaths);

    if (m_editorFunctionPath.isEmpty())
        return;

    QStringList tokens = m_editorFunctionPath.split(TreeModel::separator(), Qt::SkipEmptyParts);
    QString acc;
    for (const QString &token : tokens)
    {
        acc = acc.isEmpty() ? token : acc + TreeModel::separator() + token;
        if (!m_expandedPaths.contains(acc))
            m_expandedPaths.append(acc);
    }
}

void FunctionManager::restoreExpandedPaths()
{
    for (const QString &path : m_expandedPaths)
        m_functionTree->setItemRoleData(path, true, TreeModel::IsExpandedRole, TreeModel::NodeItem);
}

FunctionEditor *FunctionManager::currentEditor() const
{
    return m_currentEditor == nullptr ? m_sceneEditor : m_currentEditor;
}

bool FunctionManager::isEditing() const
{
    if (m_currentEditor != nullptr)
        return true;

    return false;
}

void FunctionManager::deleteFunction(quint32 fid)
{
    Function *f = m_doc->function(fid);
    if (f == nullptr)
        return;

    // if the function being deleted is currently open in an editor,
    // close the editor first to avoid keeping a dangling reference
    // (e.g. the RGBMatrix preview timer firing on a deleted function).
    // The editor is destroyed but the side panel is kept open, going back
    // to the function list
    if ((m_currentEditor != nullptr && m_currentEditor->functionID() == fid) ||
        (m_sceneEditor != nullptr && m_sceneEditor->functionID() == fid))
    {
        setEditorFunction(-1, false, false);

        QQuickItem *rightPanel = qobject_cast<QQuickItem*>(m_view->rootObject()->findChild<QObject *>("funcRightPanel"));
        if (rightPanel != nullptr)
            QMetaObject::invokeMethod(rightPanel, "closeEditor");
    }

    if (f->isRunning())
        f->stopAndWait();

    TardisGroup undoStep;

    /* Record the removal of every reference before the deletion itself,
     * so that undo recreates the Function first and restores them then */
    removeFunctionReferences(fid);

    QByteArray functionData = Tardis::instance()->actionToByteArray(Tardis::FunctionDelete, fid);

    m_selectedIDList.removeAll(QVariant(fid));

    // look for the tree item by the Function it refers to, since another
    // Function in the same folder may have the same name
    TreeModel *model = nullptr;
    QString folderPath;
    TreeModelItem *item = findFunctionItem(f, &model, &folderPath);

    m_doc->deleteFunction(fid);

    /* Enqueued after the deletion, to follow the actions recorded by the
     * listeners of Doc::functionRemoved (e.g. VC Cue Lists) */
    Tardis::instance()->enqueueAction(Tardis::FunctionDelete, fid, functionData, QVariant());

    if (item != nullptr)
    {
        model->removeItem(item);
        markFolderIfEmpty(folderPath);
    }

    updateFunctionCounts();
}

void FunctionManager::removeFunctionReferences(quint32 fid)
{
    Tardis *tardis = Tardis::instance();

    for (Function *function : m_doc->functions())
    {
        if (function->type() == Function::ChaserType || function->type() == Function::SequenceType)
        {
            Chaser *chaser = qobject_cast<Chaser *>(function);

            // remove from the last step, so that undo restores the indices
            for (int i = chaser->stepsCount() - 1; i >= 0; i--)
            {
                if (chaser->steps().at(i).fid != fid)
                    continue;

                tardis->enqueueAction(Tardis::ChaserRemoveStep, chaser->id(),
                                      tardis->actionToByteArray(Tardis::ChaserRemoveStep, chaser->id(), i),
                                      QVariant());
                chaser->removeStep(i);
            }
        }
        else if (function->type() == Function::CollectionType)
        {
            Collection *collection = qobject_cast<Collection *>(function);
            int index = collection->functions().indexOf(fid);

            if (index != -1)
            {
                tardis->enqueueAction(Tardis::CollectionRemoveFunction, collection->id(),
                                      QVariant::fromValue(UIntPair(fid, index)),
                                      QVariant::fromValue(UIntPair(fid, index)));
                collection->removeFunction(fid);
            }
        }
    }

    // calling setStartupFunctionID with the current startup Function unsets it
    if (m_doc->startupFunction() == fid)
        setStartupFunctionID(fid);
}

void FunctionManager::deleteFunctions(QVariantList IDList)
{
    TardisGroup undoStep;

    for (QVariant &fID : IDList)
    {
        Function *f = m_doc->function(fID.toInt());
        if (f == nullptr)
            continue;

        if (f->isRunning())
            f->stop(FunctionParent::master());

        if (m_selectedIDList.contains(fID))
            m_selectedIDList.removeAll(fID);

        deleteFunction(f->id());
    }

    emit selectedFunctionCountChanged(m_selectedIDList.count());
}

void FunctionManager::moveFunction(quint32 fID, QString newPath)
{
    Function *f = m_doc->function(fID);
    if (f == nullptr)
        return;

    QString newPathSlashed = newPath;
    newPathSlashed.replace(TreeModel::separator(), "/");

    // look for the tree item while the Function still has its old path
    TreeModel *model = nullptr;
    QString folderPath;
    TreeModelItem *item = findFunctionItem(f, &model, &folderPath);

    Tardis::instance()->enqueueAction(Tardis::FunctionSetPath, f->id(), f->path(true), newPathSlashed);
    f->setPath(newPathSlashed);

    updateFunctionTreeItem(f, item, model, folderPath);
}

void FunctionManager::moveFunctions(QString newPath)
{
    newPath.replace('/', TreeModel::separator());
    const QChar sep = TreeModel::separator();

    const bool movingFunctions = !m_selectedIDList.isEmpty();
    const bool movingFolders = !m_selectedFolderList.isEmpty();

    qDebug() << "Moving" << m_selectedIDList.count() << "functions to" << newPath;

    for (QVariant &fID : m_selectedIDList)
        moveFunction(fID.toUInt(), newPath);

    // The drop target and its ancestors are no longer empty
    if (movingFunctions || movingFolders)
        unmarkEmptyFolder(newPath);

    if (movingFolders)
    {
        const QStringList selectedFolders = m_selectedFolderList;

        for (const QString &path : selectedFolders)
        {
            if (path.isEmpty())
                continue;

            // Disallow dropping a folder into itself or any of its descendants.
            if (path == newPath || (!newPath.isEmpty() && newPath.startsWith(path + sep)))
                continue;

            QStringList tokens = path.split(TreeModel::separator());
            if (tokens.isEmpty())
                continue;

            QString newAbsPath;
            if (newPath.isEmpty())
                newAbsPath = tokens.last();
            else
                newAbsPath = newPath + sep + tokens.last();

            if (newAbsPath == path)
                continue;

            setFolderPath(path, newAbsPath, false);
        }
    }

    //updateFunctionsTree();
}

QString FunctionManager::suggestedCloneName(quint32 fid) const
{
    Function *func = m_doc->function(fid);
    if (func == nullptr)
        return QString();

    return uniqueFunctionName(func->name() + tr(" (Copy)"));
}

bool FunctionManager::cloneFunctions(QString customName)
{
    QVariantList sourceIDs = m_selectedIDList;
    QVariantList cloneIDs;

    bool useCustomName = !customName.isEmpty() && sourceIDs.count() == 1;

    if (useCustomName && m_doc->functionByName(customName) != nullptr)
        return false;

    for (QVariant &fidVar : sourceIDs)
    {
        Function *func = m_doc->function(fidVar.toUInt());
        if (func == nullptr)
            continue;

        Function* copy = func->createCopy(m_doc, false);
        if (copy != nullptr)
        {
            copy->setName(useCustomName ? customName : uniqueFunctionName(copy->name() + tr(" (Copy)")));

            if (m_doc->addFunction(copy) == false)
            {
                delete copy;
                continue;
            }

            cloneIDs.append(QVariant(copy->id()));

            /* If the cloned Function is a Sequence,
             * clone the bound Scene too */
            if (func->type() == Function::SequenceType)
            {
                Sequence *sequence = qobject_cast<Sequence *>(copy);
                quint32 sceneID = sequence->boundSceneID();
                Function *scene = m_doc->function(sceneID);
                if (scene != nullptr)
                {
                    Function *sceneCopy = scene->createCopy(m_doc);
                    if (sceneCopy != nullptr)
                    {
                        sequence->setBoundSceneID(sceneCopy->id());
                        Tardis::instance()->enqueueAction(Tardis::FunctionCreate, sceneCopy->id(), QVariant(),
                                                          Tardis::instance()->actionToByteArray(Tardis::FunctionCreate, sceneCopy->id()));
                    }
                }
            }

            Tardis::instance()->enqueueAction(Tardis::FunctionCreate, copy->id(), QVariant(),
                                              Tardis::instance()->actionToByteArray(Tardis::FunctionCreate, copy->id()));
        }
    }

    if (cloneIDs.isEmpty())
        return true;

    /* Make the clones the new selection, moving any
     * running preview from the originals to the clones */
    for (QVariant &fidVar : m_selectedIDList)
    {
        Function *f = m_doc->function(fidVar.toUInt());
        if (m_previewEnabled && f != nullptr)
        {
            Tardis::instance()->enqueueAction(Tardis::FunctionStop, f->id(), true, false);
            f->stop(FunctionParent::master());
        }
    }

    m_selectedIDList = cloneIDs;
    m_selectedFolderList.clear();

    for (QVariant &fidVar : m_selectedIDList)
    {
        Function *f = m_doc->function(fidVar.toUInt());
        if (m_previewEnabled && f != nullptr)
        {
            Tardis::instance()->enqueueAction(Tardis::FunctionStart, f->id(), false, true);
            f->start(m_doc->masterTimer(), FunctionParent::master());
        }
    }

    /* The clones were added to the tree when they were added to the Doc,
     * so just move the selection onto them. Rebuilding the whole tree
     * would reset the view and lose its scroll position */
    m_functionTree->setSingleSelection(nullptr);
    for (QVariant &fidVar : m_selectedIDList)
    {
        Function *f = m_doc->function(fidVar.toUInt());
        if (f == nullptr)
            continue;

        QString fPath = f->path(true).replace("/", TreeModel::separator());
        TreeModel *model = m_functionTree;
        if (fPath.isEmpty() == false)
        {
            TreeModelItem *node = m_functionTree->itemAtPath(fPath, TreeModel::NodeItem);
            if (node == nullptr || node->hasChildren() == false)
                continue;
            model = node->children();
        }
        model->setItemRoleData(model->itemAtPath(f->name(), TreeModel::LeafItem), 2, TreeModel::IsSelectedRole);
    }

    emitFunctionCounts();
    emit selectedFolderCountChanged(0);
    emit selectedFunctionCountChanged(m_selectedIDList.count());

    return true;
}

void FunctionManager::deleteEditorItems(QVariantList list)
{
    if (m_currentEditor != nullptr)
        m_currentEditor->deleteItems(list);
}

bool FunctionManager::deleteCurrentEditorItems()
{
    if (m_currentEditor == nullptr)
        return false;

    return m_currentEditor->requestDeleteItems();
}

void FunctionManager::deleteSequenceFixtures(QVariantList list)
{
    if (m_sceneEditor == nullptr)
        return;

    // First remove fixtures from the Sequence steps
    ChaserEditor *chaserEditor = qobject_cast<ChaserEditor*>(m_currentEditor);
    chaserEditor->removeFixtures(list);

    // Then delete the fixtures from the Scene
    m_sceneEditor->deleteItems(list);
}

bool FunctionManager::renameSelectedItems(QString newName, bool numbering, int startNumber, int digits)
{
    if (m_selectedIDList.isEmpty() && m_selectedFolderList.isEmpty())
        return false;

    int currNumber = startNumber;

    // rename folders first
    for (QString &path : m_selectedFolderList)
    {
        if (setFolderPath(path, newName, true) == false)
            return false;
    }

    for (QVariant &id : m_selectedIDList) // C++11
    {
        Function *f = m_doc->function(id.toUInt());
        if (f == nullptr)
            continue;

        QString fName = newName.simplified();

        if (numbering)
        {
            fName = QString("%1 %2").arg(fName).arg(currNumber, digits, 10, QChar('0'));
            currNumber++;
        }

        if (m_doc->functionByName(fName) != nullptr)
            return false;

        // Renaming the Function via setName() below triggers Function::nameChanged,
        // which slotFunctionNameChanged() uses to relocate the tree item by its
        // classRef (not by its old name), so it stays correct even if another
        // Function currently shares the same name.
        Tardis::instance()->enqueueAction(Tardis::FunctionSetName, f->id(), f->name(), fName);
        f->setName(fName);
    }

    return true;
}

int FunctionManager::selectedFunctionCount() const
{
    return m_selectedIDList.count();
}

QStringList FunctionManager::audioExtensions() const
{
    return m_doc->audioPluginCache()->getSupportedFormats();
}

QStringList FunctionManager::pictureExtensions() const
{
    return Video::getPictureCapabilities();
}

QStringList FunctionManager::videoExtensions() const
{
    return Video::getVideoCapabilities();
}

/*********************************************************************
 * Folders
 *********************************************************************/

void FunctionManager::selectFolder(QString path, bool multiSelection)
{
    qDebug() << "Selected folder:" << path << multiSelection;

    if (multiSelection == false && !path.isEmpty())
    {
        m_selectedFolderList.clear();
        m_selectedIDList.clear();
        emit selectedFunctionCountChanged(0);
    }

    if (path.isEmpty())
        return;

    // a multiple selection of a folder already selected deselects it
    if (multiSelection && m_selectedFolderList.contains(path))
    {
        m_selectedFolderList.removeAll(path);
    }
    else
    {
        m_selectedFolderList.append(path);
        m_rangeAnchorID = Function::invalidId();
        m_rangeAnchorFolder = path;
    }

    emit selectedFolderCountChanged(m_selectedFolderList.count());
    emit itemClicked(App::FolderDragItem);
}

int FunctionManager::selectedFolderCount() const
{
    return m_selectedFolderList.count();
}

bool FunctionManager::setFolderPath(QString oldAbsPath, QString newPath, bool isRelative)
{
    if (oldAbsPath.isEmpty() || newPath.isEmpty())
        return false;

    QStringList tokens = oldAbsPath.split(TreeModel::separator());
    QString newAbsPath;

    if (isRelative)
    {
        // path separators are not allowed in folder names
        newPath.replace('/', '-').replace(TreeModel::separator(), '-');
        tokens.removeLast();
        tokens.append(newPath);
        newAbsPath = tokens.join(TreeModel::separator());

        if (newAbsPath == oldAbsPath)
            return true;

        // renaming a folder as one of its siblings would show both
        if (m_functionTree->itemAtPath(newAbsPath, TreeModel::NodeItem) != nullptr)
            return false;

        // change the item label first
        m_functionTree->setItemRoleData(oldAbsPath, tokens.last(), TreeModel::LabelRole, TreeModel::NodeItem);
        // once label has changed, the item can now be accessed with the new path
        m_functionTree->setItemRoleData(newAbsPath, tokens.last(), TreeModel::PathRole, TreeModel::NodeItem);
    }
    else
    {
        newAbsPath = newPath;
    }

    tokens = newAbsPath.split(TreeModel::separator());

    qDebug() << "Folder path changed from" << oldAbsPath << "to" << newAbsPath;

    const QString treePrefix = oldAbsPath + TreeModel::separator();
    const QString funcOldPrefix = QString(oldAbsPath).replace(TreeModel::separator(), "/");
    const QString funcNewPrefix = QString(newAbsPath).replace(TreeModel::separator(), "/");

    auto hasTreePrefix = [&oldAbsPath, &treePrefix](const QString &path) {
        return path == oldAbsPath || path.startsWith(treePrefix);
    };

    auto hasFuncPrefix = [&funcOldPrefix](const QString &path) {
        return path == funcOldPrefix || path.startsWith(funcOldPrefix + "/");
    };

    // the folders moved are rebuilt at their new path: keep them expanded as they were
    QStringList expandedPaths;
    if (isRelative == false)
        collectExpandedPaths(m_functionTree, QString(), expandedPaths);

    QStringList movedEmptyFolders;
    for (int i = 0; i < m_emptyFolderList.count(); ++i)
    {
        const QString currentPath = m_emptyFolderList.at(i);
        if (!hasTreePrefix(currentPath))
            continue;

        const QString suffix = currentPath.mid(oldAbsPath.length());
        const QString updatedPath = newAbsPath + suffix;
        m_emptyFolderList[i] = updatedPath;

        if (!movedEmptyFolders.contains(updatedPath))
            movedEmptyFolders.append(updatedPath);
    }

    for (Function *f : m_doc->functions())
    {
        QString funcPath = f->path(true);
        if (!hasFuncPrefix(funcPath))
            continue;

        QString repPath = funcPath;
        repPath.replace(0, funcOldPrefix.length(), funcNewPrefix);
        if (isRelative)
        {
            Tardis::instance()->enqueueAction(Tardis::FunctionSetPath, f->id(), funcPath, repPath);
            f->setPath(repPath);
        }
        else
        {
            repPath.replace("/", TreeModel::separator());
            moveFunction(f->id(), repPath);
        }
    }

    if (isRelative == false)
    {
        m_functionTree->removeItem(oldAbsPath, TreeModel::NodeItem);

        // moving the Functions out marked the old folders as empty, but they are gone now
        for (int i = m_emptyFolderList.count() - 1; i >= 0; i--)
        {
            if (hasTreePrefix(m_emptyFolderList.at(i)))
                m_emptyFolderList.removeAt(i);
        }

        QStringList parentTokens = oldAbsPath.split(TreeModel::separator());
        parentTokens.removeLast();
        markFolderIfEmpty(parentTokens.join(TreeModel::separator()));

        if (!movedEmptyFolders.isEmpty())
        {
            std::sort(movedEmptyFolders.begin(), movedEmptyFolders.end(),
                      [](const QString &left, const QString &right) {
                return left.count(TreeModel::separator()) < right.count(TreeModel::separator());
            });

            QVariantList folderParams;
            folderParams.append(QVariant()); // classRef
            folderParams.append(App::FolderDragItem); // type

            for (const QString &folderPath : movedEmptyFolders)
            {
                QStringList folderTokens = folderPath.split(TreeModel::separator(), Qt::SkipEmptyParts);
                if (folderTokens.isEmpty())
                    continue;

                QString folderName = folderTokens.takeLast();
                QString folderBasePath = folderTokens.join(TreeModel::separator());
                m_functionTree->addItem(folderName, folderParams, folderBasePath,
                                        TreeModel::EmptyNode | TreeModel::Expanded);
            }
        }

        for (const QString &path : std::as_const(expandedPaths))
        {
            if (hasTreePrefix(path))
                m_functionTree->setItemRoleData(newAbsPath + path.mid(oldAbsPath.length()), true,
                                                TreeModel::IsExpandedRole, TreeModel::NodeItem);
        }
    }

    for (int i = 0; i < m_selectedFolderList.count(); ++i)
    {
        const QString selectedPath = m_selectedFolderList.at(i);
        if (!hasTreePrefix(selectedPath))
            continue;

        const QString suffix = selectedPath.mid(oldAbsPath.length());
        m_selectedFolderList[i] = newAbsPath + suffix;

        // a moved folder is a new tree item, which must show it is still selected
        if (isRelative == false)
            m_functionTree->setItemRoleData(m_selectedFolderList.at(i), 2,
                                            TreeModel::IsSelectedRole, TreeModel::NodeItem);
    }

    //m_functionTree->printTree();

    return true;
}

bool FunctionManager::createFolder(QString folderName)
{
    QString compPath;

    // path separators are not allowed in folder names
    folderName.replace('/', '-').replace(TreeModel::separator(), '-');

    QString basePath = currentInsertPath();
    basePath.replace("/", TreeModel::separator());

    if (basePath.isEmpty())
        compPath = folderName;
    else
        compPath = QString("%1%2%3").arg(basePath).arg(TreeModel::separator()).arg(folderName);

    // check if a folder with the same name already exists
    if (m_emptyFolderList.contains(compPath) ||
        m_functionTree->itemAtPath(compPath, TreeModel::NodeItem) != nullptr)
        return false;

    // Function paths use '/' as separator, while folder paths in the tree
    // use TreeModel::separator(). Match on a folder boundary, so that
    // e.g. "Foo" is not taken by "Foobar"
    QString slashedPath = QString(compPath).replace(TreeModel::separator(), '/');
    for (Function *f : m_doc->functions())
    {
        QString funcPath = f->path(true);
        if (funcPath.compare(slashedPath, Qt::CaseInsensitive) == 0 ||
            funcPath.startsWith(slashedPath + '/', Qt::CaseInsensitive))
            return false;
    }

    m_emptyFolderList.append(compPath);

    QVariantList params;
    params.append(QVariant()); // classRef
    params.append(App::FolderDragItem); // type

    m_functionTree->addItem(folderName, params, basePath, TreeModel::EmptyNode | TreeModel::Expanded);
    //m_functionTree->printTree();

    return true;
}

void FunctionManager::deleteSelectedFolders()
{
    TardisGroup undoStep;

    for (QString &path : m_selectedFolderList)
    {
        // Function paths use '/' as separator, while folder paths in the tree
        // use TreeModel::separator(). Convert before comparing.
        QString slashedPath = QString(path).replace(TreeModel::separator(), '/');

        // A folder listed as empty may still hold Functions hidden by the
        // filters, so look for them in any case
        for (Function *func : m_doc->functions())
        {
            if (func == nullptr)
                continue;

            QString funcPath = func->path(true);
            // Delete a function if it lives in this folder or in any of its subfolders,
            // matching on a folder boundary to avoid catching sibling folders that
            // share the same prefix (e.g. "Foo" must not match "Foobar").
            if (funcPath == slashedPath || funcPath.startsWith(slashedPath + '/'))
                deleteFunction(func->id());
        }

        // The folder and the empty subfolders nested under it are not backed
        // by any function, so remove them from the empty folder list as well.
        for (int i = m_emptyFolderList.count() - 1; i >= 0; i--)
        {
            const QString &emptyPath = m_emptyFolderList.at(i);
            if (emptyPath == path || emptyPath.startsWith(path + TreeModel::separator()))
                m_emptyFolderList.removeAt(i);
        }

        m_functionTree->removeItem(path, TreeModel::NodeItem);

        QStringList parentTokens = path.split(TreeModel::separator());
        parentTokens.removeLast();
        markFolderIfEmpty(parentTokens.join(TreeModel::separator()));
    }

    m_selectedFolderList.clear();
    emit selectedFolderCountChanged(0);
}

/*********************************************************************
 * DMX values (dumping and Scene editor)
 *********************************************************************/

void FunctionManager::dumpDmxValues(QList<SceneValue> dumpValues, QList<quint32> selectedFixtures,
                                    quint32 channelMask, QString sceneName, quint32 sceneID, bool nonZeroOnly)
{
    qDebug() << "[DUMP] # of values:" << dumpValues.count();
    qDebug() << "[DUMP] Selected fixture IDs:" << selectedFixtures;
    qDebug() << "[DUMP] Channel mask:" << channelMask;
    qDebug() << "[DUMP] Scene name/ID:" << sceneName << sceneID;
    qDebug() << "[DUMP] Only non-zero?" << nonZeroOnly;

    TardisGroup undoStep;

    QList<Universe*> ua = m_doc->inputOutputMap()->claimUniverses();

    // 1- load current pre-GM values from all the universes
    QByteArray preGMValues(ua.size() * UNIVERSE_SIZE, 0);

    for (int i = 0; i < ua.count(); ++i)
    {
        const int offset = i * UNIVERSE_SIZE;
        preGMValues.replace(offset, UNIVERSE_SIZE, ua.at(i)->preGMValues());
        if (ua.at(i)->passthrough())
        {
            for (int j = 0; j < UNIVERSE_SIZE; ++j)
            {
                const int ofs = offset + j;
                preGMValues[ofs] =
                    static_cast<char>(ua.at(i)->applyPassthrough(j, static_cast<uchar>(preGMValues[ofs])));
            }
        }
    }

    m_doc->inputOutputMap()->releaseUniverses(false);

    // 2- determine if we're dumping on a new or existing Scene
    Scene *targetScene = nullptr;
    Sequence *targetSequence = nullptr;
    if (sceneID != Function::invalidId())
    {
        Function *targetFunction = m_doc->function(sceneID);
        if (targetFunction == nullptr)
            return;

        if (targetFunction->type() == Function::SequenceType)
        {
            targetSequence = qobject_cast<Sequence*>(targetFunction);
            if (targetSequence == nullptr)
                return;

            targetScene = qobject_cast<Scene*>(m_doc->function(targetSequence->boundSceneID()));
        }
        else
        {
            targetScene = qobject_cast<Scene*>(targetFunction);
        }

        if (targetScene == nullptr)
            return;
    }
    else
    {
        targetScene = new Scene(m_doc);
        targetScene->setName(sceneName);
    }

    // 3- prepare the fixture list. If 'all channels' is required,
    // selectedFixtures list will be empty

    QList<Fixture *> fixtureList;
    bool allChannels = false;
    for (quint32 fixtureID : selectedFixtures)
    {
        Fixture *fixture = m_doc->fixture(fixtureID);
        if (fixture != nullptr)
            fixtureList.append(fixture);
    }

    if (fixtureList.isEmpty())
    {
        fixtureList.append(m_doc->fixtures());
        allChannels = true;
    }

    // 4- iterate over all channels of all gathered fixtures and collect values
    QList<SceneValue> dumpedValues;
    for (Fixture *fixture : fixtureList)
    {
        for (quint32 chIndex = 0; chIndex < fixture->channels(); chIndex++)
        {
            // cross-universe fixtures channels may not be contiguous
            quint32 absAddress = fixture->channelAddress(chIndex);
            if (absAddress >= quint32(preGMValues.size()))
                continue;

            if (allChannels)
            {
                uchar value = preGMValues.at(absAddress);
                if (!nonZeroOnly || (nonZeroOnly && value > 0))
                {
                    SceneValue scv(fixture->id(), chIndex, value);
                    int index = dumpedValues.indexOf(scv);
                    if (index == -1)
                        dumpedValues.append(scv);
                    else
                        dumpedValues.replace(index, scv);
                }
            }
            else
            {
                const QLCChannel *channel = fixture->channel(chIndex);
                quint32 chTypeBit = 0;

                if (channel->group() == QLCChannel::Intensity)
                {
                    if (channel->colour() == QLCChannel::NoColour)
                        chTypeBit |= App::DimmerType;
                    else
                        chTypeBit |= App::ColorType;
                }
                else
                {
                    chTypeBit |= (1 << channel->group());
                }

                if (channelMask & chTypeBit)
                {
                    uchar value = preGMValues.at(absAddress);
                    SceneValue scv(fixture->id(), chIndex, value);
                    int matchVal = dumpValues.indexOf(scv);
                    if (matchVal != -1)
                        scv.value = dumpValues.at(matchVal).value;

                    int index = dumpedValues.indexOf(scv);
                    if (index == -1)
                        dumpedValues.append(scv);
                    else
                        dumpedValues.replace(index, scv);
                }
            }
        }
    }

    for (SceneValue &scv : dumpedValues)
    {
        // a new Scene is sent as a whole when added to the project
        if (sceneID != Function::invalidId() && targetSequence == nullptr)
        {
            QVariant currentVal;
            if (targetScene->checkValue(scv))
                currentVal.setValue(SceneValue(scv.fxi, scv.channel, targetScene->value(scv.fxi, scv.channel)));
            Tardis::instance()->enqueueAction(Tardis::SceneSetChannelValue, targetScene->id(), currentVal,
                                              QVariant::fromValue(scv));
        }
        targetScene->setValue(scv);
    }

    if (targetSequence != nullptr)
    {
        int targetStepIndex = -1;
        if (m_currentEditor != nullptr && m_currentEditor->functionType() == Function::SequenceType &&
            m_currentEditor->functionID() == targetSequence->id())
        {
            ChaserEditor *chaserEditor = qobject_cast<ChaserEditor*>(m_currentEditor);
            if (chaserEditor != nullptr)
            {
                targetStepIndex = chaserEditor->playbackIndex();
                if (targetStepIndex < 0 || targetStepIndex >= targetSequence->stepsCount())
                    targetStepIndex = (targetSequence->stepsCount() > 0) ? 0 : -1;
            }
        }

        QList<ChaserStep> oldSteps = targetSequence->steps();
        targetSequence->applyDumpValues(dumpedValues, targetStepIndex);

        /* Record what changed in the steps: the dumped values and the
         * channels added to every step to keep them aligned with the bound Scene */
        Tardis *tardis = Tardis::instance();
        for (int i = 0; i < targetSequence->stepsCount(); i++)
        {
            if (i >= oldSteps.count())
            {
                tardis->enqueueAction(Tardis::ChaserAddStep, targetSequence->id(), QVariant(),
                                      tardis->actionToByteArray(Tardis::ChaserAddStep, targetSequence->id(), i));
                continue;
            }

            for (const SceneValue &scv : targetSequence->stepAt(i)->values)
            {
                QVariant oldValue;
                int valIndex = oldSteps.at(i).values.indexOf(scv);
                if (valIndex != -1)
                {
                    if (oldSteps.at(i).values.at(valIndex).value == scv.value)
                        continue;
                    oldValue = QVariantList({ i, QVariant::fromValue(oldSteps.at(i).values.at(valIndex)) });
                }

                tardis->enqueueAction(Tardis::ChaserSetStepValue, targetSequence->id(), oldValue,
                                      QVariantList({ i, QVariant::fromValue(scv) }));
            }
        }
    }

    // 5- add Scene to the project, if needed
    if (sceneID == Function::invalidId())
    {
        if (sceneName.isEmpty())
            targetScene->setName(QString("%1 %2").arg(targetScene->name()).arg(m_doc->nextFunctionID() + 1));
        else
            targetScene->setName(sceneName);

        if (m_doc->addFunction(targetScene) == true)
        {
            setPreviewEnabled(false);
            Tardis::instance()->enqueueAction(Tardis::FunctionCreate, targetScene->id(), QVariant(),
                                              Tardis::instance()->actionToByteArray(Tardis::FunctionCreate, targetScene->id()));
            emit sceneCountChanged();
        }
        else
            delete targetScene;
    }
}

quint32 FunctionManager::getChannelTypeMask(quint32 fxID, quint32 channel)
{
    Fixture *fixture = m_doc->fixture(fxID);
    if (fixture == nullptr)
        return 0;

    const QLCChannel *ch = fixture->channel(channel);
    if (ch == nullptr)
        return 0;

    quint32 chTypeBit = 0;

    if (ch->group() == QLCChannel::Intensity)
    {
        if (ch->colour() == QLCChannel::NoColour)
            chTypeBit |= App::DimmerType;
        else
            chTypeBit |= App::ColorType;
    }
    else
    {
        chTypeBit |= (1 << ch->group());
    }

    return chTypeBit;
}

void FunctionManager::dumpOnNewScene(QList<SceneValue> dumpValues, QList<quint32> selectedFixtures,
                                     quint32 channelMask, QString name)
{
    if (dumpValues.isEmpty() || channelMask == 0)
        return;

    Scene *newScene = new Scene(m_doc);

    for (SceneValue &sv : dumpValues)
    {
        if (selectedFixtures.count() && selectedFixtures.contains(sv.fxi) == false)
            continue;

        quint32 chTypeBit = getChannelTypeMask(sv.fxi, sv.channel);

        if (channelMask & chTypeBit)
            newScene->setValue(sv);
    }

    if (name.isEmpty())
        newScene->setName(QString("%1 %2").arg(newScene->name()).arg(m_doc->nextFunctionID() + 1));
    else
        newScene->setName(name);

    if (m_doc->addFunction(newScene) == true)
    {
        setPreviewEnabled(false);
        Tardis::instance()->enqueueAction(Tardis::FunctionCreate, newScene->id(), QVariant(),
                                          Tardis::instance()->actionToByteArray(Tardis::FunctionCreate, newScene->id()));
    }
    else
        delete newScene;
}

void FunctionManager::dumpOnScene(QList<SceneValue> dumpValues, QList<quint32> selectedFixtures,
                                  quint32 channelMask, quint32 sceneID)
{
    if (dumpValues.isEmpty() || channelMask == 0)
        return;

    Scene *scene = qobject_cast<Scene *>(m_doc->function(sceneID));

    if (scene == nullptr)
        return;

    for (SceneValue &sv : dumpValues)
    {
        if (selectedFixtures.count() && selectedFixtures.contains(sv.fxi) == false)
            continue;

        quint32 chTypeBit = getChannelTypeMask(sv.fxi, sv.channel);

        if (channelMask & chTypeBit)
        {
            QVariant currentVal, newVal;
            uchar currDmxValue = scene->value(sv.fxi, sv.channel);
            currentVal.setValue(SceneValue(sv.fxi, sv.channel, currDmxValue));
            newVal.setValue(sv);
            if (currentVal != newVal || sv.value != currDmxValue)
            {
                Tardis::instance()->enqueueAction(Tardis::SceneSetChannelValue, scene->id(), currentVal, newVal);
                scene->setValue(sv);
            }
        }
    }
}

bool FunctionManager::acceptsSceneValues()
{
    if (m_currentEditor == nullptr)
        return false;

    if (m_currentEditor->functionType() == Function::SceneType ||
        m_currentEditor->functionType() == Function::SequenceType)
        return true;

    return false;
}

void FunctionManager::setChannelValue(quint32 fxID, quint32 channel, uchar value)
{
    FunctionEditor *editor = m_currentEditor;
    SceneValue scv(fxID, channel, value);
    QVariant currentVal, newVal;

    if (editor == nullptr)
        return;

    if (editor->functionType() == Function::SequenceType)
    {
        ChaserEditor *cEditor = qobject_cast<ChaserEditor *>(editor);
        if (cEditor != nullptr)
            cEditor->setSequenceStepValue(scv);

        // Keep the Sequence bound Scene in sync with the edited step so
        // SceneEditor views (like the bottom fixture console) update live.
        // This is recorded too, so that peers and undo follow the bound Scene
        editor = m_sceneEditor;
    }

    if (editor != nullptr && editor->functionType() == Function::SceneType)
    {
        Scene *scene = qobject_cast<Scene *>(m_doc->function(editor->functionID()));
        if (scene == nullptr)
            return;

        newVal.setValue(scv);

        if (scene->checkValue(scv) == false)
        {
            Tardis::instance()->enqueueAction(Tardis::SceneSetChannelValue, scene->id(), QVariant(), newVal);
            scene->setValue(fxID, channel, value);
        }
        else
        {
            uchar currDmxValue = scene->value(fxID, channel);
            currentVal.setValue(SceneValue(fxID, channel, currDmxValue));

            if (currentVal != newVal || value != currDmxValue)
            {
                Tardis::instance()->enqueueAction(Tardis::SceneSetChannelValue, scene->id(), currentVal, newVal);
                if (scene->isRunning())
                    scene->setValue(scv, false, false);
                else
                    scene->setValue(fxID, channel, value);
            }
        }
    }
}

void FunctionManager::addFunctionTreeItem(Function *func)
{
    if (func == nullptr || func->isVisible() == false)
        return;

    QQmlEngine::setObjectOwnership(func, QQmlEngine::CppOwnership);

    /* A tree item is registered under the name the Function has when it is
       added, so a rename made elsewhere would leave it under the old name.
       The connection is unique, as this is called on every tree rebuild */
    connect(func, SIGNAL(nameChanged(quint32)), this, SLOT(slotFunctionNameChanged(quint32)),
            static_cast<Qt::ConnectionType>(Qt::AutoConnection | Qt::UniqueConnection));

    // the folder of the Function and its parents are no longer empty
    unmarkEmptyFolder(functionTreePath(func));

    insertFunctionTreeItem(func);
}

TreeModelItem *FunctionManager::insertFunctionTreeItem(Function *func)
{
    if (func == nullptr || func->isVisible() == false)
        return nullptr;

    if ((m_filter != 0 && (m_filter & func->type()) == 0) ||
        (m_searchFilter.length() >= SEARCH_MIN_CHARS && func->name().contains(m_searchFilter, Qt::CaseInsensitive) == false))
        return nullptr;

    int flags = m_searchFilter.length() >= SEARCH_MIN_CHARS ? TreeModel::Expanded : 0;

    // set the selection along with the item, so that the views show it
    if (m_selectedIDList.contains(QVariant(func->id())))
        flags |= TreeModel::Selected;

    QVariantList params;
    params.append(QVariant::fromValue(func)); // classRef
    params.append(App::FunctionDragItem); // type

    return m_functionTree->addItem(func->name(), params, functionTreePath(func), flags);
}

void FunctionManager::updateFunctionTreeItem(Function *func, TreeModelItem *item,
                                             TreeModel *model, const QString &folderPath)
{
    QString fPath = functionTreePath(func);

    if (item != nullptr)
    {
        if (item->label() == func->name() && folderPath == fPath)
            return;

        model->removeItem(item);
        markFolderIfEmpty(folderPath);
    }

    unmarkEmptyFolder(fPath);
    insertFunctionTreeItem(func);
}

QString FunctionManager::functionTreePath(Function *func) const
{
    return func->path(true).replace("/", TreeModel::separator());
}

TreeModel *FunctionManager::folderModel(const QString &treePath) const
{
    if (treePath.isEmpty())
        return m_functionTree;

    TreeModelItem *node = m_functionTree->itemAtPath(treePath, TreeModel::NodeItem);
    if (node == nullptr || node->hasChildren() == false)
        return nullptr;

    return node->children();
}

static TreeModelItem *findItemByFunction(TreeModel *model, Function *func, const QString &basePath,
                                         TreeModel **itemModel, QString *folderPath)
{
    if (model == nullptr)
        return nullptr;

    const QList<TreeModelItem *> items = model->items();

    for (TreeModelItem *item : items)
    {
        QVariantList data = item->data();
        if (data.isEmpty() || data.at(0).value<Function *>() != func)
            continue;

        *itemModel = model;
        *folderPath = basePath;
        return item;
    }

    for (TreeModelItem *item : items)
    {
        if (item->hasChildren() == false)
            continue;

        QString path = basePath.isEmpty() ? item->label()
                                          : basePath + TreeModel::separator() + item->label();
        TreeModelItem *found = findItemByFunction(item->children(), func, path, itemModel, folderPath);
        if (found != nullptr)
            return found;
    }

    return nullptr;
}

TreeModelItem *FunctionManager::findFunctionItem(Function *func, TreeModel **model, QString *folderPath) const
{
    if (func == nullptr)
        return nullptr;

    // the item is most likely in the folder of the Function, but it can be
    // anywhere if the Function path was changed outside this manager
    QString fPath = functionTreePath(func);
    TreeModel *folder = folderModel(fPath);

    if (folder != nullptr)
    {
        for (TreeModelItem *item : folder->items())
        {
            QVariantList data = item->data();
            if (data.isEmpty() || data.at(0).value<Function *>() != func)
                continue;

            *model = folder;
            *folderPath = fPath;
            return item;
        }
    }

    return findItemByFunction(m_functionTree, func, QString(), model, folderPath);
}

void FunctionManager::unmarkEmptyFolder(const QString &treePath)
{
    QStringList tokens = treePath.split(TreeModel::separator(), Qt::SkipEmptyParts);
    QString acc;
    for (const QString &token : tokens)
    {
        acc = acc.isEmpty() ? token : acc + TreeModel::separator() + token;
        m_emptyFolderList.removeAll(acc);
    }
}

void FunctionManager::markFolderIfEmpty(const QString &treePath)
{
    if (treePath.isEmpty() || m_emptyFolderList.contains(treePath))
        return;

    TreeModel *model = folderModel(treePath);
    if (model == nullptr || model->rowCount() > 0)
        return;

    // the folder still holds Functions hidden by the filters
    QString slashedPath = QString(treePath).replace(TreeModel::separator(), '/');
    for (Function *f : m_doc->functions())
    {
        QString funcPath = f->path(true);
        if (funcPath == slashedPath || funcPath.startsWith(slashedPath + '/'))
            return;
    }

    // the folder is still shown, so keep track of it as any other empty folder
    m_emptyFolderList.append(treePath);
}

void FunctionManager::updateFunctionCounts()
{
    m_sceneCount = m_chaserCount = m_sequenceCount = m_efxCount = 0;
    m_collectionCount = m_rgbMatrixCount = m_scriptCount = 0;
    m_showCount = m_audioCount = m_videoCount = 0;

    for (Function *func : m_doc->functions())
    {
        if (func == nullptr || func->isVisible() == false)
            continue;

        switch (func->type())
        {
            case Function::SceneType: m_sceneCount++; break;
            case Function::ChaserType: m_chaserCount++; break;
            case Function::SequenceType: m_sequenceCount++; break;
            case Function::EFXType: m_efxCount++; break;
            case Function::CollectionType: m_collectionCount++; break;
            case Function::RGBMatrixType: m_rgbMatrixCount++; break;
            case Function::ScriptType: m_scriptCount++; break;
            case Function::ShowType: m_showCount++; break;
            case Function::AudioType: m_audioCount++; break;
            case Function::VideoType: m_videoCount++; break;
            default:
            break;
        }
    }

    emitFunctionCounts();
}

void FunctionManager::updateFunctionsTree()
{
    auto caseInsensitiveLess = [](const QString &left, const QString &right) {
        return QString::localeAwareCompare(left.toCaseFolded(), right.toCaseFolded()) < 0;
    };

    auto functionLess = [&caseInsensitiveLess](Function *left, Function *right) {
        if (left == nullptr || right == nullptr)
            return left != nullptr;

        QString leftPath = left->path(true);
        QString rightPath = right->path(true);
        if (leftPath.compare(rightPath, Qt::CaseInsensitive) != 0)
            return caseInsensitiveLess(leftPath, rightPath);

        return caseInsensitiveLess(left->name(), right->name());
    };

    QStringList pathsList;
    QList<Function *> sortedFunctions = m_doc->functions();
    std::sort(sortedFunctions.begin(), sortedFunctions.end(), functionLess);

    storeExpandedPaths();

    m_functionTree->clear();

    for (Function *func : sortedFunctions)
    {
        QString fPath = func->path(true);
        if (pathsList.contains(fPath) == false)
            pathsList.append(fPath);
        addFunctionTreeItem(func);
    }

    // the Functions added may have filled some folders listed as empty
    QStringList sortedEmptyFolders = m_emptyFolderList;
    std::sort(sortedEmptyFolders.begin(), sortedEmptyFolders.end(), caseInsensitiveLess);

    QVariantList folderParams;
    folderParams.append(QVariant()); // classRef
    folderParams.append(App::FolderDragItem); // type

    for (QString &path : pathsList)
    {
        QString treePath = path.replace("/", TreeModel::separator());
        m_functionTree->setPathData(treePath, folderParams);
    }

    for (QString &folderPath : sortedEmptyFolders)
    {
        QStringList tokens = folderPath.split(TreeModel::separator());
        if (tokens.isEmpty())
            continue;
        QString fName = tokens.last();
        QString basePath;
        if (tokens.count() > 1)
        {
            tokens.takeLast();
            basePath = tokens.join(TreeModel::separator());
        }
        m_functionTree->addItem(fName, folderParams, basePath, TreeModel::EmptyNode | TreeModel::Expanded);
    }

    restoreExpandedPaths();

    // the selected folders are new tree items: show they are still selected,
    // or drop them from the selection if the tree doesn't show them anymore
    for (int i = m_selectedFolderList.count() - 1; i >= 0; i--)
    {
        const QString path = m_selectedFolderList.at(i);
        if (m_functionTree->itemAtPath(path, TreeModel::NodeItem) == nullptr)
            m_selectedFolderList.removeAt(i);
        else
            m_functionTree->setItemRoleData(path, 2, TreeModel::IsSelectedRole, TreeModel::NodeItem);
    }
    emit selectedFolderCountChanged(m_selectedFolderList.count());

    //m_functionTree->printTree(); // enable for debug purposes

    updateFunctionCounts();

    emit functionsListChanged();
}

void FunctionManager::emitFunctionCounts()
{
    emit sceneCountChanged();
    emit chaserCountChanged();
    emit sequenceCountChanged();
    emit efxCountChanged();
    emit collectionCountChanged();
    emit rgbMatrixCountChanged();
    emit scriptCountChanged();
    emit showCountChanged();
    emit audioCountChanged();
    emit videoCountChanged();
}

void FunctionManager::slotDocClearing()
{
    clearTree();
    updateFunctionCounts();
    emit selectedFunctionCountChanged(0);
    emit selectedFolderCountChanged(0);
}

void FunctionManager::slotDocLoaded()
{
    setPreviewEnabled(false);
    updateFunctionsTree();
}

void FunctionManager::slotFunctionAdded(quint32 fid)
{
    if (m_doc->loadStatus() == Doc::Loading)
        return;

    Function *func = m_doc->function(fid);
    addFunctionTreeItem(func);
    updateFunctionCounts();
}

void FunctionManager::slotFunctionNameChanged(quint32 fid)
{
    refreshFunctionTreeItem(fid);
}

void FunctionManager::refreshFunctionTreeItem(quint32 fid)
{
    Function *func = m_doc->function(fid);
    if (func == nullptr)
        return;

    // the item is found by the Function it refers to, since the name and
    // the path it is registered under are the ones the Function had before
    TreeModel *model = nullptr;
    QString folderPath;
    TreeModelItem *item = findFunctionItem(func, &model, &folderPath);
    if (item == nullptr)
        return;

    updateFunctionTreeItem(func, item, model, folderPath);
}
