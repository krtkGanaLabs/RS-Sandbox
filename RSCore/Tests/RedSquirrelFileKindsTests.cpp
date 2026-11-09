#include <gtest/gtest.h>

#include "RedSquirrelFileKinds.h"

using namespace redsquirrel;

TEST(RedSquirrelFileKinds, NameThenExtensionThenFirstLineThenBytes)
{
	EXPECT_EQ(DetectFileKind("src/CMakeLists.txt").id, "cmake");          // the whole name wins over .txt
	EXPECT_EQ(DetectFileKind("Makefile").id, "make");
	EXPECT_EQ(DetectFileKind("Src/Logger/Logger.h").id, "cpp");
	EXPECT_EQ(DetectFileKind("README.MD").viewer, FileViewer::Markdown);
	EXPECT_EQ(DetectFileKind("docs/report.html").viewer, FileViewer::Html);
	EXPECT_EQ(DetectFileKind("APACE_RedSquirrel.vcxproj").id, "xml");
	EXPECT_EQ(DetectFileKind("tools/run", "#!/usr/bin/env python3\nprint(1)").id, "python");
	EXPECT_EQ(DetectFileKind("page", "<!DOCTYPE html>\n<p>x</p>").viewer, FileViewer::Html);
	EXPECT_EQ(DetectFileKind("blob", std::string_view("ab\0cd", 5)).viewer, FileViewer::Binary);
	EXPECT_EQ(DetectFileKind("notes").viewer, FileViewer::Text);
}
