#include <string>
#include <type_traits>

#include "gtest/gtest.h"
#include "phaser/testdata/GeneratorEdgeCases.phaser.h"

namespace {

using foo::bar::phaser::AbortField;
using foo::bar::phaser::Holder;
using foo::bar::phaser::Limits;
using foo::bar::phaser::RecursiveValue;

TEST(GeneratorEdgeCasesTest, MessagesDefinedLaterRoundTrip) {
  Holder holder;
  holder.mutable_later()->set_value(1);
  holder.mutable_later()->set_name("later");
  holder.add_laters().set_value(2);
  holder.add_laters().set_value(3);
  holder.mutable_choice_later()->set_value(4);
  holder.mutable_nested()->mutable_later()->set_value(5);
  holder.mutable_other_inner()->mutable_later()->set_name("inner");

  const std::string wire = holder.SerializeAsString();
  ASSERT_FALSE(wire.empty());

  Holder parsed;
  ASSERT_TRUE(parsed.ParseFromString(wire));
  EXPECT_EQ(parsed.later().value(), 1);
  EXPECT_EQ(parsed.later().name(), "later");
  ASSERT_EQ(parsed.laters_size(), 2u);
  EXPECT_EQ(parsed.laters(0).value(), 2);
  EXPECT_EQ(parsed.laters(1).value(), 3);
  ASSERT_TRUE(parsed.has_choice_later());
  EXPECT_EQ(parsed.choice_case(), Holder::kChoiceLater);
  EXPECT_EQ(parsed.choice_later().value(), 4);
  EXPECT_EQ(parsed.nested().later().value(), 5);
  EXPECT_EQ(parsed.other_inner().later().name(), "inner");
  EXPECT_EQ(parsed.SerializeAsString(), wire);

  // The oneof discriminator is a Case enum whose enumerators have the field
  // numbers as values, like protobuf's.
  static_assert(std::is_same_v<decltype(holder.choice_case()),
                               Holder::ChoiceCase>);
  EXPECT_EQ(Holder::CHOICE_NOT_SET, 0);
  EXPECT_EQ(Holder::kChoiceLater, 3);
  EXPECT_EQ(Holder::kCount, 4);
  holder.set_count(9);
  EXPECT_EQ(holder.choice_case(), Holder::kCount);

  Holder copied;
  copied.CopyFrom(holder);
  EXPECT_EQ(copied.SerializeAsString(), holder.SerializeAsString());
}

TEST(GeneratorEdgeCasesTest, RecursiveMessagesRoundTrip) {
  RecursiveValue root;
  auto list = root.mutable_list_value();
  list->add_values().set_text("a");
  auto entry = list->add_values().mutable_map_value()->add_values();
  entry.set_key("k");
  entry.mutable_value()->set_text("deep");
  EXPECT_EQ(root.kind_case(), RecursiveValue::kListValue);

  const std::string wire = root.SerializeAsString();
  ASSERT_FALSE(wire.empty());

  RecursiveValue parsed;
  ASSERT_TRUE(parsed.ParseFromString(wire));
  EXPECT_EQ(parsed.kind_case(), RecursiveValue::kListValue);
  ASSERT_EQ(parsed.list_value().values_size(), 2u);
  EXPECT_EQ(parsed.list_value().values(0).text(), "a");
  const auto second = parsed.list_value().values(1);
  const auto &map_value = second.map_value();
  ASSERT_EQ(map_value.values_size(), 1u);
  EXPECT_EQ(map_value.values(0).key(), "k");
  EXPECT_EQ(map_value.values(0).value().text(), "deep");
  EXPECT_EQ(parsed.SerializeAsString(), wire);

  RecursiveValue cloned;
  ASSERT_TRUE(cloned.CloneFrom(root).ok());
  EXPECT_EQ(cloned.SerializeAsString(), wire);
}

TEST(GeneratorEdgeCasesTest, FieldNamedAbort) {
  AbortField message;
  message.set_abort("stop");
  message.set_value(3);

  AbortField parsed;
  ASSERT_TRUE(parsed.ParseFromString(message.SerializeAsString()));
  EXPECT_EQ(parsed.abort(), "stop");
  EXPECT_EQ(parsed.value(), 3);
}

TEST(GeneratorEdgeCasesTest, FieldNamedLikeAPresenceAccessor) {
  Limits limits;
  EXPECT_FALSE(limits._phaser_has_limit());
  EXPECT_FALSE(limits._phaser_has_later());

  limits.set_has_limit(true);
  limits.set_limit(3);
  limits.mutable_has_later()->set_value(6);
  limits.mutable_later()->set_value(7);

  EXPECT_TRUE(limits.has_limit());
  EXPECT_EQ(limits.limit(), 3);
  EXPECT_TRUE(limits._phaser_has_limit());
  EXPECT_TRUE(limits._phaser_has_later());

  Limits parsed;
  ASSERT_TRUE(parsed.ParseFromString(limits.SerializeAsString()));
  EXPECT_TRUE(parsed.has_limit());
  EXPECT_EQ(parsed.limit(), 3);
  EXPECT_EQ(parsed.has_later().value(), 6);
  EXPECT_EQ(parsed.later().value(), 7);
}

}  // namespace
