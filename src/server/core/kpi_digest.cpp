/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: kpi_digest.cpp
**
**/

#include "nxcore.h"
#include <nxcrypto.h>
#include <algorithm>
#include <cmath>

/**
 * Version of canonical serialization (leading byte of serialized input)
 */
#define DIGEST_FORMAT_VERSION 0x01

/**
 * Writer of canonical serialization: integers are little-endian at fixed width, floating point numbers are written
 * as IEEE 754 bit pattern with all NaN values replaced by the canonical quiet NaN, strings are UTF-8 with 32 bit length prefix.
 */
class DigestWriter
{
private:
   SHA256_STATE m_state;

public:
   DigestWriter()
   {
      SHA256Init(&m_state);
   }

   void writeInteger(uint64_t value, int size)
   {
      BYTE bytes[8];
      for(int i = 0; i < size; i++)
         bytes[i] = static_cast<BYTE>(value >> (i * 8));
      SHA256Update(&m_state, bytes, size);
   }

   void write(uint8_t value) { writeInteger(value, 1); }
   void write(int16_t value) { writeInteger(static_cast<uint16_t>(value), 2); }
   void write(int32_t value) { writeInteger(static_cast<uint32_t>(value), 4); }
   void write(uint32_t value) { writeInteger(value, 4); }
   void write(int64_t value) { writeInteger(static_cast<uint64_t>(value), 8); }

   void write(double value)
   {
      uint64_t bits;
      if (std::isnan(value))
         bits = _ULL(0x7FF8000000000000);
      else
         memcpy(&bits, &value, sizeof(bits));
      writeInteger(bits, 8);
   }

   void write(const char *value)
   {
      size_t length = strlen(value);
      write(static_cast<uint32_t>(length));
      SHA256Update(&m_state, value, length);
   }

   void write(const wchar_t *value)
   {
      char *utf8 = UTF8StringFromWideString(value);
      write(utf8);
      MemFree(utf8);
   }

   void finish(char *digest)
   {
      BYTE hash[SHA256_DIGEST_SIZE];
      SHA256Final(&m_state, hash);
      BinToStrExAL(hash, SHA256_DIGEST_SIZE, digest, 0, 0);
   }
};

/**
 * Bit pattern of floating point number for ordering of samples
 */
static inline uint64_t DoubleBits(double value)
{
   uint64_t bits;
   memcpy(&bits, &value, sizeof(bits));
   return bits;
}

/**
 * Order of samples within series: by timestamp, samples with equal timestamps by content
 */
static bool CompareSamples(const AttributedSample *s1, const AttributedSample *s2)
{
   if (s1->timestamp.asMilliseconds() != s2->timestamp.asMilliseconds())
      return s1->timestamp.asMilliseconds() < s2->timestamp.asMilliseconds();
   if (DoubleBits(s1->value) != DoubleBits(s2->value))
      return DoubleBits(s1->value) < DoubleBits(s2->value);
   if (s1->attributes.quality != s2->attributes.quality)
      return s1->attributes.quality < s2->attributes.quality;
   return s1->attributes.methodId < s2->attributes.methodId;
}

/**
 * Calculate digest of computation input: SHA-256 over canonical serialization of the input and time zone rule of the
 * facility, as lowercase hexadecimal string (buffer of 65 characters). Digest does not depend on the order of series,
 * samples, profile entries and proxies within the input. Bounds of samples that have none are not part of the digest.
 */
void CalculateKpiInputDigest(const ComputationInput& input, const char *timeZoneRule, char *digest)
{
   DigestWriter writer;
   writer.write(static_cast<uint8_t>(DIGEST_FORMAT_VERSION));

   writer.write(input.facilityId);
   writer.write(static_cast<int64_t>(input.dayStart));
   writer.write(static_cast<int64_t>(input.dayEnd));
   writer.write(input.marginSeconds);
   writer.write(timeZoneRule);

   std::vector<const ResolvedSeries*> series;
   series.reserve(input.series.size());
   for(const ResolvedSeries& s : input.series)
      series.push_back(&s);
   std::sort(series.begin(), series.end(),
      [] (const ResolvedSeries *s1, const ResolvedSeries *s2) { return s1->binding.dciId < s2->binding.dciId; });

   writer.write(static_cast<uint32_t>(series.size()));
   std::vector<const AttributedSample*> samples;
   for(const ResolvedSeries *s : series)
   {
      const ResolvedBinding& b = s->binding;
      writer.write(b.slotTag);
      writer.write(b.qualifier);
      writer.write(static_cast<int16_t>(b.component));
      writer.write(static_cast<int16_t>(b.role));
      writer.write(static_cast<int16_t>(b.kind));
      writer.write(b.unitFactor);
      writer.write(b.nominalInterval);
      writer.write(b.ratedPower);
      writer.write(b.measurementBasis);
      writer.write(b.dciId);
      writer.write(b.ownerId);
      writer.write(b.bindingObjectId);
      writer.write(b.bindingObjectClass);

      samples.clear();
      samples.reserve(s->samples.size());
      for(const AttributedSample& sample : s->samples)
         samples.push_back(&sample);
      std::sort(samples.begin(), samples.end(), CompareSamples);

      writer.write(static_cast<uint32_t>(samples.size()));
      for(const AttributedSample *sample : samples)
      {
         writer.write(sample->timestamp.asMilliseconds());
         writer.write(sample->value);
         writer.write(static_cast<int16_t>(sample->attributes.quality));
         writer.write(static_cast<uint8_t>(sample->attributes.bounded ? 1 : 0));
         writer.write(sample->attributes.bounded ? sample->attributes.lower : 0.0);
         writer.write(sample->attributes.bounded ? sample->attributes.upper : 0.0);
         writer.write(sample->attributes.completeness);
         writer.write(sample->attributes.methodId);
      }
   }

   std::vector<const MeteringProfileEntry*> profile;
   profile.reserve(input.profile.size());
   for(const MeteringProfileEntry& e : input.profile)
      profile.push_back(&e);
   std::sort(profile.begin(), profile.end(),
      [] (const MeteringProfileEntry *e1, const MeteringProfileEntry *e2) { return wcscmp(e1->slotTag, e2->slotTag) < 0; });

   writer.write(static_cast<uint32_t>(profile.size()));
   for(const MeteringProfileEntry *e : profile)
   {
      writer.write(e->slotTag);
      writer.write(static_cast<int16_t>(e->component));
      writer.write(static_cast<int16_t>(e->state));
      writer.write(e->expectedBindings);
      writer.write(e->summingClass);
      writer.write(e->summingDomainType);
      writer.write(e->measurementBasis);
   }

   std::vector<const ProxyDeclaration*> proxies;
   proxies.reserve(input.proxies.size());
   for(const ProxyDeclaration& p : input.proxies)
      proxies.push_back(&p);
   std::sort(proxies.begin(), proxies.end(),
      [] (const ProxyDeclaration *p1, const ProxyDeclaration *p2) { return p1->id < p2->id; });

   writer.write(static_cast<uint32_t>(proxies.size()));
   for(const ProxyDeclaration *p : proxies)
   {
      writer.write(p->id);
      writer.write(p->slotTag);
      writer.write(static_cast<int16_t>(p->component));
      writer.write(static_cast<uint8_t>(p->kind));
      writer.write(p->dailyQuantity);
   }

   writer.finish(digest);
}
