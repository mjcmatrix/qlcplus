/*
  Q Light Controller Plus
  modelselector.h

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

#ifndef MODELSELECTOR_H
#define MODELSELECTOR_H

#include <QQuickItem>
#include <QObject>

class ListModel;

class ModelSelector : public QObject
{
    Q_OBJECT

    Q_PROPERTY(int itemsCount READ itemsCount NOTIFY itemsCountChanged)

public:
    explicit ModelSelector(QObject *parent = 0);
    ~ModelSelector();

    /** Add an entry to the selected items list.
     *  With no $keyModifiers, every previous item in the list will be
     *  deselected. With Ctrl, an item already selected is deselected.
     *  With Shift, the items between the previously selected one (the anchor)
     *  and $index replace the selection. Ctrl+Shift adds them instead. */
    Q_INVOKABLE void selectItem(int index, ListModel *model, int keyModifiers);

    /** Same as Shift + selectItem for $index, for touch screens where there is no
     *  Shift key: to be called on a press-and-hold. It works also right after
     *  a press has selected $index with selectItem. With $additive the range
     *  is added to the current selection, as with Ctrl+Shift */
    Q_INVOKABLE void extendSelection(int index, ListModel *model, bool additive = false);

    /** Reset the currently active selection */
    Q_INVOKABLE void resetSelection(ListModel *model);

    /** Return the list of the currently selected
     *  item indices, as list of QVariant */
    Q_INVOKABLE QVariantList itemsList() const;

    /** Return the number of items currently selected */
    int itemsCount() const;

private:
    void selectSingleItem(int index, ListModel *model);
    void deselectSingleItem(int index, ListModel *model);

signals:
    void itemsCountChanged(int itemsCount);
    void itemSelectionChanged(int itemIndex, bool selected);

private:
    /** List of the currently selected item indices */
    QList <quint32> m_selectedIndices;

    /** The previously selected item index, which is the anchor of a range */
    int m_previousIndex;

    /** The anchor before the last single selection of an item */
    int m_priorIndex;

    /** The number of items currently selected (e.g. Functions, Fixtures, etc..) */
    int m_itemsCount;
};

#endif // MODELSELECTOR_H
