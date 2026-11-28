#pragma once

#include <string>

// Moves a book into the Read folder with its sidecars, layout cache, bookmarks
// and recents entry, as finishing it in the reader does. Returns the new path,
// or "" when the book is already there or the move failed.
std::string archiveBookToReadFolder(const std::string& srcPath);

// The Read folder, and whether a path lies inside it.
const char* readFolderPath();
bool isReadFolderPath(const std::string& path);

// True when a book with this file name already sits in the Read folder.
bool readFolderHasBook(const std::string& path);
