#pragma once

#include <QAbstractListModel>
#include <QVariantList>
#include <QVariantMap>

class SidebarModel : public QAbstractListModel {
public:
  using QAbstractListModel::QAbstractListModel;

  int rowCount(const QModelIndex &parent = {}) const override {
    return parent.isValid() ? 0 : rows.size();
  }

  QVariant data(const QModelIndex &index, int role) const override {
    return role == Row && index.isValid() && index.row() >= 0 && index.row() < rows.size()
        ? rows.at(index.row()) : QVariant{};
  }

  QHash<int, QByteArray> roleNames() const override { return {{Row, "row"}}; }
  QVariantList snapshot() const { return rows; }

  void update(const QVariantList &next) {
    if (rows == next)
      return;
    const auto sameRow = [](const QVariant &first, const QVariant &second) {
      const auto a = first.toMap(), b = second.toMap();
      return a.value("kind") == b.value("kind") && a.value("id") == b.value("id");
    };
    // Selection and task status changes keep their delegates and viewport.
    // A structural edit can still keep the common rows on both sides.
    const int shared = qMin(rows.size(), next.size());
    int start = 0;
    while (start < shared && sameRow(rows.at(start), next.at(start)))
      ++start;
    int suffix = 0;
    while (suffix < shared - start &&
           sameRow(rows.at(rows.size() - 1 - suffix), next.at(next.size() - 1 - suffix)))
      ++suffix;
    const int oldEnd = rows.size() - suffix, newEnd = next.size() - suffix;
    if (start < oldEnd) {
      beginRemoveRows({}, start, oldEnd - 1);
      rows.remove(start, oldEnd - start);
      endRemoveRows();
    }
    if (start < newEnd) {
      beginInsertRows({}, start, newEnd - 1);
      rows.insert(start, newEnd - start, QVariant{});
      for (int position = start; position < newEnd; ++position)
        rows[position] = next.at(position);
      endInsertRows();
    }
    for (int position = 0; position < next.size(); ++position) {
      if (rows.at(position) != next.at(position)) {
        rows[position] = next.at(position);
        const auto changed = index(position);
        emit dataChanged(changed, changed, {Row});
      }
    }
  }

private:
  enum { Row = Qt::UserRole + 1 };
  QVariantList rows;
};
