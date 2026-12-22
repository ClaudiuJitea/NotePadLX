// The EditorConfig core for the NotePadLX port of the EditorConfig plugin: which properties apply to a file.
// Written for NotePadLX from the EditorConfig specification (https://spec.editorconfig.org), in place of the
// editorconfig-core-c library the Windows plugin links. GNU General Public License version 2 or later.

#pragma once

#include <string>
#include <utility>
#include <vector>

namespace ecore
{
	using Properties = std::vector<std::pair<std::string, std::string>>; // name = value, in the order first set

	// The properties of the file at an absolute path: the .editorconfig files from the root (root = true, or "/") down
	// to the file's directory, each section whose glob matches the path, later ones overriding earlier ones.
	Properties propertiesOf(const std::string& absolutePath, std::string* error = nullptr);

	// Does a section glob of the .editorconfig in `dir` match `path`? (exposed for the tests)
	bool globMatches(const std::string& dir, const std::string& glob, const std::string& path);
}
