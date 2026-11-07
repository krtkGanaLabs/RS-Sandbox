#include <gtest/gtest.h>

#include <fstream>
#include <string>

#include "RedSquirrelHash.h"
#include "RedSquirrelIds.h"

using namespace redsquirrel;

TEST(RedSquirrelHash, Sha256MatchesKnownDigests)
{
	Sha256 empty;
	EXPECT_EQ(empty.HexDigest(), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	Sha256 abc;
	abc.Update("abc");
	EXPECT_EQ(abc.HexDigest(), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	Sha256 long_;
	long_.Update(std::string(1000, 'x'));   // spans several blocks
	EXPECT_EQ(long_.HexDigest(), "44f8354494a5ba03ba1792a8d3e9c534c47a9181980fde7a3f44b06ef2ae7c7f");
}

TEST(RedSquirrelHash, Blake2bMatchesTheReferenceValues)
{
	Blake2b hash;
	hash.Update(std::string(300, 'x'));
	EXPECT_EQ(hash.HexDigest(), "5aa7fbbf37986bb2a5d547c0d3c4d4326a24d786e7d57bf93fc784176e38b33d");
}

TEST(RedSquirrelHash, FileHashReadsTheWholeFile)
{
	const auto file = std::filesystem::temp_directory_path() / "redsquirrel_hash_test.txt";
	std::ofstream(file, std::ios::binary) << std::string(1000, 'x');
	EXPECT_EQ(Sha256OfFile(file), "44f8354494a5ba03ba1792a8d3e9c534c47a9181980fde7a3f44b06ef2ae7c7f");
	std::filesystem::remove(file);
	EXPECT_EQ(Sha256OfFile(file), "");
}

TEST(RedSquirrelIds, IdsAreStableForAnySpelling)
{
	EXPECT_EQ(NormalisePath("\\D:\\Code\\APACE\\"), "d:/code/apace");
	const std::string repository = RepositoryId("D:\\Code\\APACE");
	EXPECT_EQ(repository, "604cc25435ffbad7ed14ffae");
	EXPECT_EQ(RepositoryId("d:/code/apace/"), repository);
	EXPECT_EQ(FileId(repository, "Src\\Axis.cpp"), "cdd35d89306229646e1f4a81");
}

TEST(RedSquirrelIds, NowIsUtcIsoWithMicroseconds)
{
	const std::string now = NowUtc();
	ASSERT_EQ(now.size(), 32u);
	EXPECT_EQ(now[10], 'T');
	EXPECT_EQ(now.substr(26), "+00:00");
}
