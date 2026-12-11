// ESP32 do-not-disturb ranges (esp32/main/dnd.c)
#include "dnd.h"
#include "test.h"

#define T(h, m)	((h) * 60u + (m))

TEST(dnd_valid)
{
	CHECK(dnd_valid(""));
	CHECK(dnd_valid("22:00-07:00"));
	CHECK(dnd_valid("22:00-07:00,13:00-14:30"));
	CHECK(dnd_valid("00:00-06:00,06:00-12:00,12:00-18:00,18:00-23:59"));
	CHECK(!dnd_valid("22:00-07:00,"));
	CHECK(!dnd_valid("22:00"));
	CHECK(!dnd_valid("22:00-22:00"));
	CHECK(!dnd_valid("24:00-07:00"));
	CHECK(!dnd_valid("22:60-07:00"));
	CHECK(!dnd_valid("2:00-07:00"));
	CHECK(!dnd_valid("22:00-07:00 "));
	CHECK(!dnd_valid("22:00-07:00;13:00-14:00"));
	CHECK(!dnd_valid("01:00-02:00,03:00-04:00,05:00-06:00,07:00-08:00,09:00-10:00"));
	CHECK(!dnd_valid(",22:00-07:00"));
	CHECK(!dnd_valid("22.00-07:00"));
	CHECK(!dnd_valid("22:00-"));
	CHECK(!dnd_valid("22:00-07"));
	CHECK(!dnd_valid("22:00-24:00"));
	CHECK(!dnd_valid("00:00-00:00"));
	CHECK(dnd_valid("00:01-00:00"));
	CHECK(dnd_valid("22:00-07:00,22:00-07:00"));
	// whole day
	CHECK(!dnd_valid("00:00-10:00,08:00-18:00,16:00-02:00"));
	CHECK(!dnd_valid("00:00-12:00,12:00-00:00"));
	CHECK(!dnd_valid("08:00-20:00,19:00-09:00"));
	CHECK(!dnd_valid("06:00-12:00,00:00-06:00,18:00-00:00,12:00-18:00"));
}

TEST(dnd_left)
{
	const char *night = "22:00-07:00", *two = "22:00-07:00,13:00-14:30";

	CHECK_EQ(dnd_left("", T(23, 0)), 0);
	CHECK_EQ(dnd_left(night, T(21, 59)), 0);
	CHECK_EQ(dnd_left(night, T(22, 0)), 9 * 60);
	CHECK_EQ(dnd_left(night, T(23, 30)), 7 * 60 + 30);
	CHECK_EQ(dnd_left(night, T(0, 0)), 7 * 60);
	CHECK_EQ(dnd_left(night, T(6, 59)), 1);
	CHECK_EQ(dnd_left(night, T(7, 0)), 0);
	CHECK_EQ(dnd_left(two, T(13, 0)), 90);
	CHECK_EQ(dnd_left(two, T(14, 30)), 0);
	CHECK_EQ(dnd_left(two, T(3, 0)), 4 * 60);
	// chained and overlapping ranges, any order
	CHECK_EQ(dnd_left("06:00-08:00,22:00-06:00", T(23, 0)), 9 * 60);
	CHECK_EQ(dnd_left("05:00-08:00,22:00-06:00", T(23, 0)), 9 * 60);
	CHECK_EQ(dnd_left("22:00-06:00,23:00-01:00", T(23, 30)), 6 * 60 + 30);
	CHECK_EQ(dnd_left("23:00-01:00,22:00-06:00", T(23, 30)), 6 * 60 + 30);
	CHECK_EQ(dnd_left("00:01-00:00", T(0, 1)), 1439);
	CHECK_EQ(dnd_left("00:01-00:00", T(0, 0)), 0);
	CHECK_EQ(dnd_left("00:00-06:00,06:00-12:00,12:00-18:00,18:00-23:59", T(0, 0)), 1439);
	CHECK_EQ(dnd_left(night, T(23, 30) + 1440), 7 * 60 + 30);
	// not valid: off
	CHECK_EQ(dnd_left("00:00-12:00,12:00-00:00", T(3, 0)), 0);
	CHECK_EQ(dnd_left("junk", T(3, 0)), 0);
}
