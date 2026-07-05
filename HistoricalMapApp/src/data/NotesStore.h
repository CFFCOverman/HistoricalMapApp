#pragma once

// NotesStore — study notes, persisted to YAML.
//
// Each note captures the moment it was taken: the timeline year and the
// name of whatever was selected (civ / event / city / person), so a note
// doubles as a bookmark — "Jump to context" restores the year.
// Stored at assets/data/notes.yaml (user data; gitignored).

#include <string>
#include <vector>

namespace HistoricalMap {

	struct Note
	{
		std::string Title;
		std::string Text;
		int         Year = 0;        // timeline year when the note was taken
		std::string Context;         // selection name at creation ("" = none)
	};

	class NotesStore
	{
	public:
		bool Load(const std::string& path);
		bool Save(const std::string& path) const;

		std::vector<Note>& All() { return m_Notes; }
		const std::vector<Note>& All() const { return m_Notes; }

		// Returns the index of the new note.
		int Add(const std::string& title, int year, const std::string& context)
		{
			Note n;
			n.Title   = title.empty() ? "Untitled" : title;
			n.Year    = year;
			n.Context = context;
			m_Notes.push_back(std::move(n));
			return (int)m_Notes.size() - 1;
		}

		void Remove(int index)
		{
			if (index >= 0 && index < (int)m_Notes.size())
				m_Notes.erase(m_Notes.begin() + index);
		}

	private:
		std::vector<Note> m_Notes;
	};

} // namespace HistoricalMap
