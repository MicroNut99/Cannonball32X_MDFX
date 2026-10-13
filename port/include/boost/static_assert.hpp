/* CD32X: Cannonball only uses Boost for these two compile-time checks */
#pragma once
#define BOOST_STATIC_ASSERT(x)       static_assert((x), #x)
#define BOOST_STATIC_ASSERT_MSG(x,m) static_assert((x), m)
