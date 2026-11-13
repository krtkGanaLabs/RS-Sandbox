// Seeded defect for analysis.rsui: a null pointer is read on purpose, so MSVC Code Analysis (C6011) and clang-tidy
// (clang-analyzer-core.NullDereference) have something real to find. It lives outside git (.git/info/exclude) and outside
// the index, so no other script, count or commit hash changes. Never compiled into anything.
int ReadValue(int* value)
{
	if (value == nullptr)
	{
		return *value;
	}
	return 0;
}
