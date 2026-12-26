/*
 * Copyright 2026 Vsevolod Stakhov
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef RSPAMD_RSPAMD_CXX_UNIT_UCL_OBJECTS_HXX
#define RSPAMD_RSPAMD_CXX_UNIT_UCL_OBJECTS_HXX

#define DOCTEST_CONFIG_IMPLEMENTATION_IN_DLL
#include "doctest/doctest.h"

#include "ucl.h"

#include <memory>
#include <string>
#include <string_view>

/*
 * What rspamd relies on in the trees that the embedded libucl builds: who owns
 * the keys, what .inherit adds and which inputs are complete.
 */
TEST_SUITE("ucl objects")
{
	struct ucl_obj_deleter {
		void operator()(ucl_object_t *o) const
		{
			ucl_object_unref(o);
		}
	};
	using ucl_obj_ptr = std::unique_ptr<ucl_object_t, ucl_obj_deleter>;

	/* Returns an empty pointer if the input is refused */
	static ucl_obj_ptr parse_ucl(std::string_view in, int flags,
								 enum ucl_parse_type type = UCL_PARSE_UCL)
	{
		std::unique_ptr<struct ucl_parser, decltype(&ucl_parser_free)>
			parser{ucl_parser_new(flags), ucl_parser_free};

		if (!ucl_parser_add_chunk_full(parser.get(),
									   reinterpret_cast<const unsigned char *>(in.data()),
									   in.size(), 0, UCL_DUPLICATE_APPEND, type)) {
			return {};
		}

		return ucl_obj_ptr{ucl_parser_get_object(parser.get())};
	}

	static std::string keys_of(const ucl_object_t *obj)
	{
		std::string res;
		ucl_object_iter_t it = nullptr;
		const ucl_object_t *cur;

		while ((cur = ucl_object_iterate(obj, &it, true)) != nullptr) {
			std::size_t klen;
			const auto *key = ucl_object_keyl(cur, &klen);
			res.append(key, klen);
			res += ' ';
		}

		return res;
	}

	TEST_CASE("a copy does not need its source")
	{
		auto top = parse_ucl(R"({"scores": {"SYM": 1, "SYM": 2, "OTHER": 3}})",
							 UCL_PARSER_SAFE_FLAGS);
		REQUIRE(top);

		ucl_obj_ptr copy{ucl_object_copy(ucl_object_lookup(top.get(), "scores"))};
		REQUIRE(copy);
		top.reset();

		CHECK(keys_of(copy.get()) == "SYM OTHER ");

		const auto *values = ucl_object_lookup(copy.get(), "SYM");
		REQUIRE(values != nullptr);
		REQUIRE(ucl_object_type(values) == UCL_ARRAY);
		CHECK(ucl_array_size(values) == 2);
		CHECK(ucl_object_toint(ucl_array_head(values)) == 1);
		CHECK(ucl_object_toint(ucl_array_tail(values)) == 2);
	}

	TEST_CASE("a copy has all values of a repeated key")
	{
		/* The config syntax makes a chain of them */
		auto top = parse_ucl("obj { a = 1 }\nobj { a = 2 }\n"
							 "arr = [1]\narr = [2, 3]\n"
							 "num = 1\nnum = 2\n",
							 UCL_PARSER_DEFAULT);
		REQUIRE(top);
		const std::string expected = R"({"obj":[{"a":1},{"a":2}],"arr":[[1],[2,3]],"num":[1,2]})";

		const auto emit = [](const ucl_object_t *obj) {
			std::unique_ptr<unsigned char, decltype(&free)>
				out{ucl_object_emit(obj, UCL_EMIT_JSON_COMPACT), free};
			return std::string{reinterpret_cast<const char *>(out.get())};
		};
		REQUIRE(emit(top.get()) == expected);

		ucl_obj_ptr copy{ucl_object_copy(top.get())};
		REQUIRE(copy);
		/* A copy of the first value has the others as well */
		ucl_obj_ptr values{ucl_object_copy(ucl_object_lookup(top.get(), "obj"))};
		REQUIRE(values);
		top.reset();

		CHECK(emit(copy.get()) == expected);
		REQUIRE(values->next != nullptr);
		CHECK(ucl_object_toint(ucl_object_lookup(values->next, "a")) == 2);
	}

	TEST_CASE("an array of repeated keys does not need its first value")
	{
		auto top = parse_ucl(R"({"SYM": 1, "SYM": 2})", UCL_PARSER_SAFE_FLAGS);
		REQUIRE(top);

		auto *values = const_cast<ucl_object_t *>(ucl_object_lookup(top.get(), "SYM"));
		REQUIRE(values != nullptr);
		REQUIRE(ucl_object_type(values) == UCL_ARRAY);

		ucl_obj_ptr first{ucl_array_pop_first(values)};
		REQUIRE(first);
		first.reset();

		CHECK(keys_of(top.get()) == "SYM ");
		CHECK(ucl_object_lookup(top.get(), "SYM") == values);
	}

	TEST_CASE("inherit")
	{
		SUBCASE("a sibling")
		{
			auto top = parse_ucl("base { a = 1; b = 2; }\n"
								 "derived { .inherit \"base\"; c = 3; }\n",
								 UCL_PARSER_DEFAULT);
			REQUIRE(top);
			CHECK(ucl_object_toint(ucl_object_lookup_path(top.get(), "derived.a")) == 1);
			CHECK(ucl_object_toint(ucl_object_lookup_path(top.get(), "derived.b")) == 2);
			CHECK(ucl_object_toint(ucl_object_lookup_path(top.get(), "derived.c")) == 3);
		}

		SUBCASE("the object itself")
		{
			/* Nothing to add, unless its values are to be replaced by themselves */
			auto top = parse_ucl("base { a = 1; .inherit \"base\"; }\n", UCL_PARSER_DEFAULT);
			REQUIRE(top);
			CHECK(keys_of(ucl_object_lookup(top.get(), "base")) == "a ");
			CHECK_FALSE(parse_ucl("base { a = 1; .inherit(replace=true) \"base\"; }\n",
								  UCL_PARSER_DEFAULT));
		}

		SUBCASE("an enclosing object")
		{
			CHECK_FALSE(parse_ucl("base { a = 1; in { .inherit \"base\"; } }\n", UCL_PARSER_DEFAULT));
		}
	}

	TEST_CASE("csexp has one document")
	{
		CHECK(parse_ucl("(3:abc)", UCL_PARSER_SAFE_FLAGS, UCL_PARSE_CSEXP));
		CHECK_FALSE(parse_ucl("(3:abc)(3:def)", UCL_PARSER_SAFE_FLAGS, UCL_PARSE_CSEXP));
		CHECK_FALSE(parse_ucl("((3:abc)", UCL_PARSER_SAFE_FLAGS, UCL_PARSE_CSEXP));
	}
}

#endif
