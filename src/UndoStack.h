// Action list for undo (Ctrl+Z) / redo (Ctrl+Y).
#pragma once
#include "pch.h"

struct UndoAction
{
    std::function<void()> undo;
    std::function<void()> redo;
    std::string mergeKey; // consecutive actions with the same key (e.g. dragging a slider) merge into one
    double time = 0;
};

class UndoStack
{
public:
    static constexpr size_t kMaxActions = 300;

    void Push(UndoAction action)
    {
        m_redo.clear();
        m_undo.push_back(std::move(action));
        if (m_undo.size() > kMaxActions)
            m_undo.erase(m_undo.begin());
    }
    // The most recent action, if it can absorb a new change with this merge key.
    UndoAction* Mergeable(const std::string& key, double now, double window = 1.5)
    {
        if (key.empty() || m_undo.empty() || !m_redo.empty())
            return nullptr;
        UndoAction& top = m_undo.back();
        if (top.mergeKey == key && now - top.time < window)
            return &top;
        return nullptr;
    }
    bool CanUndo() const { return !m_undo.empty(); }
    bool CanRedo() const { return !m_redo.empty(); }
    void Undo()
    {
        if (m_undo.empty())
            return;
        UndoAction a = std::move(m_undo.back());
        m_undo.pop_back();
        a.undo();
        a.mergeKey.clear();
        m_redo.push_back(std::move(a));
    }
    void Redo()
    {
        if (m_redo.empty())
            return;
        UndoAction a = std::move(m_redo.back());
        m_redo.pop_back();
        a.redo();
        m_undo.push_back(std::move(a));
    }
    void Clear()
    {
        m_undo.clear();
        m_redo.clear();
    }

private:
    std::vector<UndoAction> m_undo;
    std::vector<UndoAction> m_redo;
};
