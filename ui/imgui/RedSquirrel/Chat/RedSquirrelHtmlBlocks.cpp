#include "RedSquirrelHtmlBlocks.h"

#include <algorithm>
#include <cctype>
#include <map>

namespace redsquirrel
{
	namespace
	{
		std::string Decode(const std::string& text)
		{
			static const std::map<std::string, std::string> kEntities = { { "&lt;", "<" }, { "&gt;", ">" }, { "&amp;", "&" }, { "&quot;", "\"" },
				{ "&#39;", "'" }, { "&apos;", "'" }, { "&nbsp;", " " }, { "&middot;", "\xC2\xB7" }, { "&rarr;", "\xE2\x86\x92" }, { "&mdash;", "\xE2\x80\x94" } };
			std::string decoded;
			for (std::size_t at = 0; at < text.size();)
			{
				bool replaced = false;
				if (text[at] == '&')
					for (const auto& [entity, character] : kEntities)
						if (text.compare(at, entity.size(), entity) == 0)
						{
							decoded += character;
							at += entity.size();
							replaced = true;
							break;
						}
				if (!replaced)
					decoded += text[at++];
			}
			return decoded;
		}

		std::string AttributeValue(const std::string& attributes, const std::string& name)
		{
			const std::size_t at = attributes.find(name + "=\"");
			if (at == std::string::npos)
				return {};
			const std::size_t start = at + name.size() + 2;
			const std::size_t end = attributes.find('"', start);
			return Decode(attributes.substr(start, end == std::string::npos ? std::string::npos : end - start));
		}

		bool HasClass(const std::string& classes, const char* name)
		{
			const std::string padded = " " + classes + " ";
			return (padded.find(std::string(" ") + name + " ") != std::string::npos);
		}

		class Builder
		{
		public:
			std::vector<HtmlCard> cards;

			void OpenCard(const std::string& classes)
			{
				FlushBlock();
				HtmlCard card;
				card.size = HasClass(classes, "small") ? "small" : HasClass(classes, "half") ? "half" : "wide";
				for (const char* tone : { "ok", "warn", "bad", "accent", "muted" })
					if (HasClass(classes, tone))
						card.tone = tone;
				cards.push_back(std::move(card));
				inCard = true;
			}

			void CloseCard()
			{
				FlushBlock();
				inCard = false;
			}

			void StartBlock(BlockKind kind, int level = 0)
			{
				FlushBlock();
				block = MarkdownBlock();
				block.kind = kind;
				block.level = level;
				open = true;
			}

			void FlushBlock()
			{
				if (!open)
					return;
				open = false;
				TrimRuns(block.runs);
				const bool empty = block.runs.empty() && block.cells.empty() && block.code.empty() && block.kind != BlockKind::Rule;
				if (!empty || block.kind == BlockKind::Image)
					Card().blocks.push_back(std::move(block));
				block = MarkdownBlock();
			}

			void Text(const std::string& raw)
			{
				if (inPre)
				{
					if (!open)
						StartBlock(BlockKind::Code);
					block.code += Decode(raw);
					return;
				}
				std::string text;
				for (char character : Decode(raw))
				{
					const bool space = std::isspace(static_cast<unsigned char>(character)) != 0;
					if (space && (text.empty() ? lastSpace : text.back() == ' '))
						continue;
					text += space ? ' ' : character;
				}
				if (text.empty() || (text == " " && !open))
					return;
				if (!open)
					StartBlock(BlockKind::Paragraph);
				if (block.kind == BlockKind::Table)
				{
					cell.push_back(Run(text));
					return;
				}
				Append(block.runs, Run(text));
				lastSpace = !text.empty() && text.back() == ' ';
			}

			void Break()
			{
				if (open && block.kind != BlockKind::Table)
					Append(block.runs, Run("\n"));
				lastSpace = true;
			}

			InlineRun Run(const std::string& text) const
			{
				return { text, style, color, link };
			}

			static void Append(std::vector<InlineRun>& runs, InlineRun run)
			{
				if (!runs.empty() && runs.back().style == run.style && runs.back().color == run.color && runs.back().target == run.target)
					runs.back().text += run.text;
				else
					runs.push_back(std::move(run));
			}

			static void TrimRuns(std::vector<InlineRun>& runs)
			{
				while (!runs.empty() && runs.front().text.find_first_not_of(" \n") == std::string::npos)
					runs.erase(runs.begin());
				if (!runs.empty())
					runs.front().text.erase(0, runs.front().text.find_first_not_of(" "));
				while (!runs.empty() && runs.back().text.find_first_not_of(" \n") == std::string::npos)
					runs.pop_back();
				if (!runs.empty())
					runs.back().text.erase(runs.back().text.find_last_not_of(" ") + 1);
			}

			HtmlCard& Card()
			{
				if (!inCard && (cards.empty() || !cards.back().plain))
				{
					HtmlCard loose;
					loose.plain = true;
					cards.push_back(std::move(loose));
				}
				return cards.back();
			}

			MarkdownBlock block;
			std::vector<InlineRun> cell;
			std::vector<std::vector<InlineRun>> row;
			bool open = false;
			bool inCard = false;
			bool inPre = false;
			bool lastSpace = true;
			uint8_t style = StylePlain;
			std::string color;
			std::string link;
			std::vector<std::string> colors;
			std::vector<int> listNumbers;   // per open list: -1 for a bullet list, else the next number
		};
	}

	std::vector<HtmlCard> HtmlToCards(const std::string& cleanedHtml)
	{
		Builder builder;
		std::vector<std::string> divs;   // "card" or "box" per open div, to know which </div> ends a card
		std::size_t at = 0;
		while (at < cleanedHtml.size())
		{
			const std::size_t tagStart = cleanedHtml.find('<', at);
			builder.Text(cleanedHtml.substr(at, (tagStart == std::string::npos ? cleanedHtml.size() : tagStart) - at));
			if (tagStart == std::string::npos)
				break;
			const std::size_t tagEnd = cleanedHtml.find('>', tagStart);
			if (tagEnd == std::string::npos)
				break;
			const std::string tag = cleanedHtml.substr(tagStart + 1, tagEnd - tagStart - 1);
			at = tagEnd + 1;
			const bool closing = !tag.empty() && tag[0] == '/';
			const std::string body = closing ? tag.substr(1) : tag;
			const std::string name = body.substr(0, body.find(' '));
			const std::string attributes = body.substr(name.size());
			const std::string classes = AttributeValue(attributes, "class");
			const auto setFlag = [&](uint8_t flag) { builder.style = static_cast<uint8_t>(closing ? builder.style & ~flag : builder.style | flag); };
			if (name == "div" || name == "section")
			{
				if (!closing)
				{
					const bool card = HasClass(classes, "card");
					divs.push_back(card ? "card" : "box");
					if (card)
						builder.OpenCard(classes);
					else
						builder.FlushBlock();
				}
				else
				{
					const std::string kind = divs.empty() ? "box" : divs.back();
					if (!divs.empty())
						divs.pop_back();
					if (kind == "card")
						builder.CloseCard();
					else
						builder.FlushBlock();
				}
			}
			else if (name == "h2" || name == "h3" || name == "h4")
			{
				if (closing)
					builder.FlushBlock();
				else
					builder.StartBlock(BlockKind::Heading, name[1] - '0');
			}
			else if (name == "p")
			{
				if (closing)
					builder.FlushBlock();
				else
					builder.StartBlock(BlockKind::Paragraph);
			}
			else if (name == "ul" || name == "ol")
			{
				builder.FlushBlock();
				if (closing && !builder.listNumbers.empty())
					builder.listNumbers.pop_back();
				else if (!closing)
					builder.listNumbers.push_back(name == "ol" ? 1 : -1);
			}
			else if (name == "li")
			{
				if (closing)
					builder.FlushBlock();
				else
				{
					const int number = builder.listNumbers.empty() ? -1 : builder.listNumbers.back();
					const int depth = builder.listNumbers.empty() ? 0 : static_cast<int>(builder.listNumbers.size()) - 1;
					builder.StartBlock(number < 0 ? BlockKind::Bullet : BlockKind::Numbered, depth);
					if (number >= 0)
						builder.block.number = builder.listNumbers.back()++;
				}
			}
			else if (name == "table")
			{
				if (closing)
					builder.FlushBlock();
				else
					builder.StartBlock(BlockKind::Table);
			}
			else if (name == "tr")
			{
				if (closing && builder.open && builder.block.kind == BlockKind::Table)
				{
					builder.block.cells.push_back(std::move(builder.row));
					builder.row.clear();
				}
			}
			else if (name == "td" || name == "th")
			{
				if (closing)
				{
					Builder::TrimRuns(builder.cell);
					builder.row.push_back(std::move(builder.cell));
					builder.cell.clear();
				}
			}
			else if (name == "pre")
			{
				builder.FlushBlock();
				builder.inPre = !closing;
			}
			else if (name == "blockquote")
			{
				if (closing)
					builder.FlushBlock();
				else
					builder.StartBlock(BlockKind::Quote);
			}
			else if (name == "hr")
				builder.StartBlock(BlockKind::Rule), builder.FlushBlock();
			else if (name == "br")
				builder.Break();
			else if (name == "img")
			{
				builder.StartBlock(BlockKind::Image);
				builder.block.code = AttributeValue(attributes, "src");
				builder.block.runs = { InlineRun{ AttributeValue(attributes, "alt"), StylePlain, std::string(), std::string() } };
				builder.FlushBlock();
			}
			else if (name == "b" || name == "strong")
				setFlag(StyleBold);
			else if (name == "i" || name == "em")
				setFlag(StyleItalic);
			else if (name == "mark")
				setFlag(StyleHighlight);
			else if (name == "code" && !builder.inPre)
				setFlag(StyleCode);
			else if (name == "a")
			{
				if (closing)
					builder.link.clear();
				else
				{
					const std::string href = AttributeValue(attributes, "href");
					builder.link = href.rfind("rs:page:", 0) == 0 ? href.substr(8) : href.rfind("rs:code:", 0) == 0 ? "code:" + href.substr(8) : std::string();
				}
				setFlag(StyleLink);
				if (builder.link.empty())
					builder.style = static_cast<uint8_t>(builder.style & ~StyleLink);
			}
			else if (name == "span" || name == "small")
			{
				if (closing)
				{
					// Back to the colour around it.
					if (!builder.colors.empty())
					{
						builder.color = builder.colors.back();
						builder.colors.pop_back();
					}
					continue;
				}
				// A colour from a status class, or from the style's color.
				std::string color = builder.color;
				for (const auto& [className, colorName] : { std::pair<const char*, const char*>{ "ok", "green" }, { "warn", "orange" }, { "bad", "red" },
					{ "accent", "accent" }, { "muted", "gray" } })
					if (HasClass(classes, className))
						color = colorName;
				const std::string styleText = AttributeValue(attributes, "style");
				const std::size_t colorAt = styleText.find("color:");
				if (colorAt != std::string::npos && (colorAt == 0 || styleText[colorAt - 1] == ' ' || styleText[colorAt - 1] == ';'))
				{
					const std::size_t end = styleText.find(';', colorAt);
					std::string value = styleText.substr(colorAt + 6, end == std::string::npos ? std::string::npos : end - colorAt - 6);
					value.erase(0, value.find_first_not_of(' '));
					value.erase(value.find_last_not_of(' ') + 1);
					color = value;
				}
				if (name == "small" && color.empty())
					color = "gray";
				builder.colors.push_back(builder.color);
				builder.color = color;
			}
		}
		builder.FlushBlock();
		return builder.cards;
	}
}
