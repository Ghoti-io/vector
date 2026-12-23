/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Vector.
 *
 * Ghoti.io Vector is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Vector is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * Documents that are read as another, plainer document says: both are lowered, and the two lists are the same.
 */

#include "../lower_helpers.h"

using namespace gvec_test;

namespace {

constexpr const char * kSize = "width=\"100\" height=\"100\"";

/** `body` is lowered to the list `plain` is lowered to. */
void ReadsAs(const std::string & body, const std::string & plain, const GVEC_Lower_Options * options = nullptr, size_t refusals = 0) {
  SCOPED_TRACE(body);
  Lowered a, b;
  LowerSvg(Svg(kSize, body), a, 0, 0, options);
  LowerSvg(Svg(kSize, plain), b, 0, 0, options);
  ASSERT_NE(a.list, nullptr);
  ASSERT_NE(b.list, nullptr);
  EXPECT_EQ(a.Refusals(), refusals);
  EXPECT_EQ(a.Items(), b.Items());
  EXPECT_EQ(gshscene_list_hash(a.list), gshscene_list_hash(b.list));
}

const std::string kStops = "<stop stop-color='blue'/><stop offset='1' stop-color='yellow'/>";

std::string Painted(const std::string & fill) {
  return "<rect width='10' height='10' fill='" + fill + "'/>";
}

}  // namespace

TEST(LowerReadsAs, APathUnderABearing) {
  const struct {
    const char * bearing;
    const char * plain;
  } cases[] = {
      {"M20 90B-90h80B0h60B90h80z", "M20 90v-80h60v80z"},
      {"M20 90b-90h80b90h60b90h80z", "M20 90v-80h60v80z"},
      {"M5 5B90l10 20v30H40V50", "M5 5l-20 10h-30H40V50"},
      {"M5 5B90m10 0q1 2 3 4t5 6", "M5 5m0 10q-2 1 -4 3t-6 5"},
      {"M5 5B90c1 2 3 4 5 6s1 2 3 4", "M5 5c-2 1 -4 3 -6 5s-2 1 -4 3"},
      {"M5 5B180a10 5 0 0 1 20 0", "M5 5a10 5 180 0 1 -20 0"},
      {"M5 5C5 9 9 5 9 15b0h10", "M5 5C5 9 9 5 9 15v10"},
      {"M5 5Q9 5 9 15b0h10", "M5 5Q9 5 9 15v10"},
      {"M5 5L5 25b0h10b0 90h10", "M5 5L5 25v10h-10"},
      {"M5 5h10b180b-90h10", "M5 5h10v10"},
      {"M5 5h10B0m10 0h10b0m10 0h10", "M5 5h10m10 0h10m10 0h10"},
  };
  for (const auto & c : cases) {
    ReadsAs(std::string("<path d='") + c.bearing + "'/>", std::string("<path d='") + c.plain + "'/>");
  }
}

TEST(LowerReadsAs, APathThatGoesOnFromTheEndOfAnArc) {
  // A quarter of a circle from the top to the right ends going down; the other way around it ends going up.
  Lowered down, up;
  LowerSvg(Svg(kSize, "<path d='M50 40A10 10 0 0 1 60 50b0h10'/>"), down);
  LowerSvg(Svg(kSize, "<path d='M60 50A10 10 0 0 0 50 40b0h10'/>"), up);
  ASSERT_EQ(down.Items(), (size_t) 1);
  ASSERT_EQ(up.Items(), (size_t) 1);
  GSHGEOM_Element e;
  ASSERT_EQ(gshgeom_path_element(gshscene_resource_path(down.Item(0).resource), 2, &e), GSHGEOM_OK);
  EXPECT_NEAR(e.curve.p[1].x, 60, 1e-9);
  EXPECT_NEAR(e.curve.p[1].y, 60, 1e-9);
  ASSERT_EQ(gshgeom_path_element(gshscene_resource_path(up.Item(0).resource), 2, &e), GSHGEOM_OK);
  EXPECT_NEAR(e.curve.p[1].x, 40, 1e-9);
  EXPECT_NEAR(e.curve.p[1].y, 40, 1e-9);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
