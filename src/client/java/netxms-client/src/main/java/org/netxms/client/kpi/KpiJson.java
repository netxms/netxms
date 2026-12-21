/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Raden Solutions
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */
package org.netxms.client.kpi;

import java.io.IOException;
import java.lang.reflect.Type;
import java.time.Instant;
import java.time.LocalDate;
import java.util.Date;
import com.google.gson.Gson;
import com.google.gson.GsonBuilder;
import com.google.gson.JsonParseException;
import com.google.gson.TypeAdapter;
import com.google.gson.stream.JsonReader;
import com.google.gson.stream.JsonToken;
import com.google.gson.stream.JsonWriter;

/**
 * JSON mapping of KPI documents. Facility-local days are strings in form YYYY-MM-DD (integer YYYYMMDD in annual snapshots
 * of format 2), points in time are ISO 8601 strings.
 */
public final class KpiJson
{
   private static final Gson gson = new GsonBuilder()
         .registerTypeAdapter(LocalDate.class, new LocalDateAdapter().nullSafe())
         .registerTypeAdapter(Date.class, new DateAdapter().nullSafe())
         .create();

   /**
    * Private constructor
    */
   private KpiJson()
   {
   }

   /**
    * Get configured Gson instance.
    *
    * @return Gson instance
    */
   public static Gson getGson()
   {
      return gson;
   }

   /**
    * Parse JSON document into given type.
    *
    * @param json JSON document
    * @param type target type
    * @return parsed object or null if document is null
    * @throws JsonParseException if document cannot be parsed
    */
   public static <T> T fromJson(String json, Type type)
   {
      return (json != null) ? gson.fromJson(json, type) : null;
   }

   /**
    * Format facility-local day for KPI request.
    *
    * @param day day
    * @return day as YYYY-MM-DD
    */
   public static String formatDay(LocalDate day)
   {
      return day.toString();
   }

   /**
    * Type adapter for facility-local days
    */
   private static class LocalDateAdapter extends TypeAdapter<LocalDate>
   {
      @Override
      public void write(JsonWriter out, LocalDate value) throws IOException
      {
         out.value(value.toString());
      }

      @Override
      public LocalDate read(JsonReader in) throws IOException
      {
         if (in.peek() == JsonToken.NUMBER)
         {
            int day = in.nextInt();
            return (day > 0) ? LocalDate.of(day / 10000, (day / 100) % 100, day % 100) : null;
         }
         return LocalDate.parse(in.nextString());
      }
   }

   /**
    * Type adapter for points in time
    */
   private static class DateAdapter extends TypeAdapter<Date>
   {
      @Override
      public void write(JsonWriter out, Date value) throws IOException
      {
         out.value(value.toInstant().toString());
      }

      @Override
      public Date read(JsonReader in) throws IOException
      {
         if (in.peek() == JsonToken.NUMBER)
         {
            long t = in.nextLong();
            return (t != 0) ? new Date(t * 1000) : null;
         }
         return Date.from(Instant.parse(in.nextString()));
      }
   }
}
