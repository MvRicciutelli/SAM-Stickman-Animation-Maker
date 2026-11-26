#ifndef VARIATIONS_H
#define VARIATIONS_H
#include <QDataStream>
#include <QList>
#include <QString>
#include <QStringList>
#include <QtGlobal>

/**
 * @brief The named alternatives a stick (StickData) or a stickfigure layer (StickFigureData) can
 *        switch between: the "Variations" tab.
 *
 * The live record IS the active variation: its own fields are what is drawn, so every edit made
 * on the canvas edits the active variation with no syncing. The others wait as owned snapshots.
 * Invariants:
 * - @c names empty means ONE implicit variation (the live record): no creation site has to set
 *   anything up, and a record that never had variations costs nothing on file.
 * - otherwise @c names and @c snapshots are parallel, @c active is a valid index, the snapshot at
 *   @c active is nullptr and every other snapshot is non-null.
 * - a snapshot's own variation list is always empty (no nesting).
 *
 * Every operation is pure data (no view, no scene): the UI applies it to an extracted FrameData
 * and rebuilds the frame from it (MyView::EditVariations()).
 *
 * @tparam T StickData or StickFigureData: needs Clone(), operator<< / operator>>, a
 *         `VariationList<T> variations` member and the two hooks CaptureVariation(const T&) and
 *         RestoreVariation(T&, const T&) declared next to it.
 */
template <class T>
struct VariationList
{
    QStringList names;     ///< one per variation; empty = the single implicit variation
    QList<T*> snapshots;   ///< owned, parallel to names; nullptr at active
    qint32 active = 0;     ///< the variation the live record shows

    VariationList() = default;
    ~VariationList() { qDeleteAll(snapshots); }
    VariationList(const VariationList &) = delete;            // owned pointers: copy through CopyFrom()
    VariationList &operator=(const VariationList &) = delete;

    /// @brief Deep copy of @p other (each snapshot cloned); what this list held is freed.
    void CopyFrom(const VariationList &other)
    {
        if (&other == this)
            return;
        Clear();
        names = other.names;
        active = other.active;
        for (T *snapshot : other.snapshots)
            snapshots.append(snapshot ? snapshot->Clone() : nullptr);
    }
    /// @brief Back to the single implicit variation, freeing every snapshot.
    void Clear()
    {
        qDeleteAll(snapshots);
        snapshots.clear();
        names.clear();
        active = 0;
    }
    /// @brief Exchanges the contents with @p other (no copy, no allocation).
    void Swap(VariationList &other)
    {
        names.swap(other.names);
        snapshots.swap(other.snapshots);
        qSwap(active, other.active);
    }
    /// @brief How many variations there are; at least 1.
    int Count() const { return qMax(1, int(names.size())); }
    /// @brief The index the live record shows (0 for the implicit variation).
    int Active() const { return names.isEmpty() ? 0 : active; }
    /// @brief Name of variation @p index; the implicit one is "Variation 1".
    QString Name(int index) const
    {
        return names.isEmpty() ? DefaultName(0) : names.value(index);
    }
    /// @brief "Variation N", with N 1-based.
    static QString DefaultName(int index) { return QStringLiteral("Variation %1").arg(index + 1); }
    /// @brief Makes the implicit variation explicit, so the list can grow.
    void Ensure()
    {
        if (!names.isEmpty())
            return;
        names << DefaultName(0);
        snapshots << nullptr;
        active = 0;
    }
    /// @brief The first "Variation N" not taken yet.
    QString UniqueName() const
    {
        int n = names.size();
        while (names.contains(DefaultName(n)))
            n++;
        return DefaultName(n);
    }
    /// @brief Restores the invariants after a load from an untrusted file: mismatched lists are
    ///        dropped, entries without a snapshot (other than the active one) removed, a snapshot
    ///        in the active slot freed.
    void Sanitize()
    {
        if (names.size() != snapshots.size() || names.isEmpty()) {
            Clear();
            return;
        }
        if (active < 0 || active >= names.size() || snapshots[active] != nullptr) {
            // the live record is the one shown: pick the first empty slot, or turn slot 0 into it
            int empty = snapshots.indexOf(nullptr);
            active = empty >= 0 ? empty : 0;
            delete snapshots[active];
            snapshots[active] = nullptr;
        }
        for (int i = names.size() - 1; i >= 0; i--) {
            if (i != active && snapshots[i] == nullptr) {
                names.removeAt(i);
                snapshots.removeAt(i);
                if (active > i)
                    active--;
            }
        }
    }
};

/// @brief CaptureVariation() of @p live with its own variation list left out of the copy (a
///        snapshot never nests one), without cloning that list first.
template <class T>
T *CaptureWithoutVariations(T &live)
{
    VariationList<T> held;
    held.Swap(live.variations);
    T *snapshot = CaptureVariation(live);
    held.Swap(live.variations);
    return snapshot;
}

/**
 * @brief Shows variation @p index: the live state goes into the active slot, @p index's snapshot
 *        comes out onto the live record (RestoreVariation()) and is freed.
 * @return false when @p index is out of range or already shown.
 */
template <class T>
bool ApplyVariation(T &live, int index)
{
    VariationList<T> &list = live.variations;
    if (list.names.isEmpty() || index < 0 || index >= list.names.size() || index == list.active)
        return false;
    T *target = list.snapshots[index];
    if (target == nullptr)
        return false; // only reachable through a broken invariant; Sanitize() prevents it on load
    T *shown = CaptureWithoutVariations(live);
    list.snapshots[list.active] = shown;
    list.snapshots[index] = nullptr;
    list.active = index;
    VariationList<T> held;
    held.Swap(live.variations);    // the restore copies the snapshot's (empty) list: keep ours aside
    RestoreVariation(live, *target);
    held.Swap(live.variations);
    delete target;
    return true;
}

/**
 * @brief Adds a copy of the shown variation, at the end, and shows it.
 * @param name its name; empty = the first free "Variation N".
 * @return the new variation's index.
 */
template <class T>
int AddVariation(T &live, const QString &name = QString())
{
    VariationList<T> &list = live.variations;
    list.Ensure();
    // the live fields stay as they are (the copy IS the live state): the old active keeps a snapshot
    T *shown = CaptureWithoutVariations(live);
    list.snapshots[list.active] = shown;
    list.names.append(name.isEmpty() ? list.UniqueName() : name);
    list.snapshots.append(nullptr);
    list.active = list.names.size() - 1;
    return list.active;
}

/**
 * @brief Inserts a copy of variation @p index right after it and shows the copy.
 * @return the copy's index, or -1 when @p index is out of range.
 */
template <class T>
int DuplicateVariation(T &live, int index)
{
    VariationList<T> &list = live.variations;
    list.Ensure();
    if (index < 0 || index >= list.names.size())
        return -1;
    const QString name = list.names[index] + QStringLiteral(" copy");
    if (index == list.active) {
        T *shown = CaptureWithoutVariations(live);
        list.snapshots[index] = shown;
        list.names.insert(index + 1, name);
        list.snapshots.insert(index + 1, nullptr);
        list.active = index + 1;
        return index + 1;
    }
    list.names.insert(index + 1, name);
    list.snapshots.insert(index + 1, list.snapshots[index]->Clone());
    if (list.active > index)
        list.active++;
    ApplyVariation(live, index + 1);
    return index + 1;
}

/**
 * @brief Deletes variation @p index; when it is the shown one, its neighbour is shown first.
 * @return false when it is the last variation: nothing changes, and the caller deletes the stick
 *         or the layer itself (a record never has zero variations).
 */
template <class T>
bool RemoveVariation(T &live, int index)
{
    VariationList<T> &list = live.variations;
    if (list.Count() <= 1)
        return false;
    if (index < 0 || index >= list.names.size())
        return true;
    if (index == list.active)
        ApplyVariation(live, index > 0 ? index - 1 : 1);
    delete list.snapshots.takeAt(index);
    list.names.removeAt(index);
    if (list.active > index)
        list.active--;
    return true;
}

/// @brief Renames variation @p index (out of range: nothing).
template <class T>
void RenameVariation(T &live, int index, const QString &name)
{
    VariationList<T> &list = live.variations;
    list.Ensure();
    if (index >= 0 && index < list.names.size())
        list.names[index] = name;
}

/**
 * @brief Writes a variation list: qint32 count (0 = the implicit one), qint32 active, then per
 *        entry its name, a bool "has a snapshot" and the snapshot's own record.
 */
template <class T>
void WriteVariations(QDataStream &stream, const VariationList<T> &list)
{
    stream << (qint32)list.names.size();
    stream << list.active;
    for (int i = 0; i < list.names.size(); i++) {
        T *snapshot = list.snapshots.value(i);
        stream << list.names[i];
        stream << (snapshot != nullptr);
        if (snapshot != nullptr)
            stream << *snapshot;
    }
}

/// @brief Reads what WriteVariations() wrote, then Sanitize()s it: the file is untrusted.
template <class T>
void ReadVariations(QDataStream &stream, VariationList<T> &list)
{
    list.Clear();
    qint32 count = 0;
    qint32 active = 0;
    stream >> count >> active;
    // a count no real record can have is a corrupt file: read nothing more
    if (stream.status() != QDataStream::Ok || count < 0 || count > 65536)
        return;
    for (qint32 i = 0; i < count; i++) {
        QString name;
        bool has_snapshot = false;
        stream >> name >> has_snapshot;
        T *snapshot = nullptr;
        if (has_snapshot && stream.status() == QDataStream::Ok) {
            snapshot = new T();
            stream >> *snapshot;
        }
        list.names.append(name);
        list.snapshots.append(snapshot);
        if (stream.status() != QDataStream::Ok)
            break;
    }
    list.active = active;
    if (stream.status() != QDataStream::Ok)
        list.Clear(); // truncated: keep the live record, drop the half-read list
    else
        list.Sanitize();
}

#endif // VARIATIONS_H
