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

import java.nio.charset.StandardCharsets;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

/**
 * Annual snapshot: header and content exactly as frozen (JSON document)
 */
public class KpiSnapshot
{
   private KpiSnapshotInfo info;
   private byte[] content;

   /**
    * Create snapshot from header and stored content.
    *
    * @param info snapshot header
    * @param content stored content (UTF-8 JSON text)
    */
   public KpiSnapshot(KpiSnapshotInfo info, byte[] content)
   {
      this.info = info;
      this.content = content;
   }

   /**
    * @return snapshot header
    */
   public KpiSnapshotInfo getInfo()
   {
      return info;
   }

   /**
    * @return content exactly as stored (UTF-8 JSON text)
    */
   public byte[] getContent()
   {
      return content;
   }

   /**
    * @return content as text
    */
   public String getContentAsText()
   {
      return new String(content, StandardCharsets.UTF_8);
   }

   /**
    * Get content parsed as JSON object.
    *
    * @return content as JSON object
    */
   public JsonObject getContentAsJson()
   {
      return JsonParser.parseString(getContentAsText()).getAsJsonObject();
   }

   /**
    * Get format of snapshot content.
    *
    * @return format version
    */
   public int getFormat()
   {
      return getContentAsJson().get("format").getAsInt();
   }

   /**
    * Get KPI window of the reporting year as it was derived at freeze time.
    *
    * @return KPI window
    */
   public KpiWindow getWindow()
   {
      return KpiJson.getGson().fromJson(getContentAsJson().get("window"), KpiWindow.class);
   }
}
