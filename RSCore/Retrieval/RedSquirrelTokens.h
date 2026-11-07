#pragma once

#include <string_view>

namespace redsquirrel
{
	// A provider-independent estimate of how many tokens a text costs, slightly on the high side for
	// code: each run of letters and digits counts one token per four characters, every other visible
	// character and every line break one token. Good enough to keep budgets; exact counts would need
	// each provider's own tokenizer.
	int EstimateTokens(std::string_view text);
}
