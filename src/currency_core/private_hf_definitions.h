// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
#pragma once 


/////// Hard forks setup //////////////////////////////
#ifndef TESTNET
//
// Mainnet
//
#  define BOOST_HF_MINIMAL_DISTANCE_BETWEEN_BOOST_AND_HF 1000  // minimal distance between boost finction and actual hardfork activation height

#  define ZANO_HARDFORK_MAINTAINERS_PUBLIC_KEY  "2343242342342342342342342342342342342342342342342342342342342343"



#  define ZANO_HARDFORK_08_AFTER_HEIGHT         9999999
#  define ZANO_HARDFORK_08_MIN_BUILD_VER        999


#else
//
// Testnet
//
#  define BOOST_HF_MINIMAL_DISTANCE_BETWEEN_BOOST_AND_HF 50   // minimal distance between boost finction and actual hardfork activation height

#  define ZANO_HARDFORK_MAINTAINERS_PUBLIC_KEY  "f88eed0077197c67ce74642904e613b2ed4d1f0c2b41ff7f3ac98e247bee145e"



#  define ZANO_HARDFORK_08_AFTER_HEIGHT         6000
#  define ZANO_HARDFORK_08_MIN_BUILD_VER        613


#endif
