#include "tests/includes/test_framework.h"

#include "ai/bearer_auth_header.h"

#include <string>

TEST_CASE(BearerAuthHeaderRejectsEmptyAndHeaderInjectionChars)
{
    REQUIRE(!BearerAuthHeader::ForToken(""));
    REQUIRE(!BearerAuthHeader::ForToken("sk-abc\rX-Injected: 1"));
    REQUIRE(!BearerAuthHeader::ForToken("sk-abc\nX-Injected: 1"));
    REQUIRE(!BearerAuthHeader::ForToken("sk-abc\r\nX-Injected: 1"));
    REQUIRE(!BearerAuthHeader::ForToken("\nsk-abc"));
    REQUIRE(!BearerAuthHeader::ForToken("sk-abc\r"));
    REQUIRE(!BearerAuthHeader::ForToken(std::string("sk-abc\0def", 10)));
    REQUIRE(!BearerAuthHeader::ForToken(std::string("sk-abc\0", 7)));

    REQUIRE(!BearerAuthHeader::ContainsHeaderControlChars("sk-valid_token.123-+/="));
    REQUIRE(BearerAuthHeader::ContainsHeaderControlChars("a\rb"));
    REQUIRE(BearerAuthHeader::ContainsHeaderControlChars("a\nb"));
    REQUIRE(BearerAuthHeader::ContainsHeaderControlChars(std::string("a\0b", 3)));

    const auto valid = BearerAuthHeader::ForToken("sk-valid-token");
    REQUIRE(valid.has_value());
    REQUIRE_EQ(*valid, std::string("Authorization: Bearer sk-valid-token"));
}
