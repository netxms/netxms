/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2024 Victor Kirhenshtein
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
package org.netxms.nxmc.resources;

import org.eclipse.swt.graphics.RGB;

/**
 * Default dark theme
 */
public class DefaultDarkTheme extends Theme
{
   /**
    * Create default dark theme
    */
   public DefaultDarkTheme()
   {
      super("Dark [built-in]");
      elements.put(".", new ThemeElement(null, null, null, 0));
      elements.put("AiAssistant.AssistantMessage", new ThemeElement(new RGB(42, 42, 45), new RGB(230, 230, 230)));
      elements.put("AiAssistant.ChatView", new ThemeElement(new RGB(53, 53, 53), null));
      elements.put("AiAssistant.UserMessage", new ThemeElement(new RGB(35, 50, 65), new RGB(185, 205, 225)));
      elements.put("Card.Title", new ThemeElement(new RGB(53, 80, 9), new RGB(240, 240, 240)));
      elements.put("Chart.Base", new ThemeElement(new RGB(53, 53, 53), new RGB(240, 240, 240)));
      elements.put("Chart.Data.1", new ThemeElement(null, new RGB(51, 160, 44)));
      elements.put("Chart.Data.2", new ThemeElement(null, new RGB(31, 120, 180)));
      elements.put("Chart.Data.3", new ThemeElement(null, new RGB(255, 127, 0)));
      elements.put("Chart.Data.4", new ThemeElement(null, new RGB(227, 26, 28)));
      elements.put("Chart.Data.5", new ThemeElement(null, new RGB(106, 61, 154)));
      elements.put("Chart.Data.6", new ThemeElement(null, new RGB(166, 206, 227)));
      elements.put("Chart.Data.7", new ThemeElement(null, new RGB(178, 223, 138)));
      elements.put("Chart.Data.8", new ThemeElement(null, new RGB(251, 154, 153)));
      elements.put("Chart.Data.9", new ThemeElement(null, new RGB(253, 191, 111)));
      elements.put("Chart.Data.10", new ThemeElement(null, new RGB(202, 178, 214)));
      elements.put("Chart.Data.11", new ThemeElement(null, new RGB(177, 89, 40)));
      elements.put("Chart.Data.12", new ThemeElement(null, new RGB(27, 158, 119)));
      elements.put("Chart.Data.13", new ThemeElement(null, new RGB(217, 95, 2)));
      elements.put("Chart.Data.14", new ThemeElement(null, new RGB(117, 112, 179)));
      elements.put("Chart.Data.15", new ThemeElement(null, new RGB(230, 171, 2)));
      elements.put("Chart.Data.16", new ThemeElement(null, new RGB(102, 166, 30)));
      elements.put("Chart.DialNeedlePin", new ThemeElement(new RGB(27, 30, 33), null));
      elements.put("Chart.DialScale", new ThemeElement(null, new RGB(118, 120, 122)));
      elements.put("Chart.Gauge", new ThemeElement(new RGB(80, 80, 80), new RGB(51, 160, 44)));
      elements.put("Chart.Grid", new ThemeElement(null, new RGB(232, 232, 232)));
      elements.put("Chart.Marker", new ThemeElement(null, new RGB(140, 165, 200)));
      elements.put("Chart.PlotArea", new ThemeElement(new RGB(53, 53, 53), new RGB(240, 240, 240)));
      elements.put("Chart.Quality.Estimated", new ThemeElement(new RGB(255, 179, 0), null));
      elements.put("Chart.Quality.Missing", new ThemeElement(new RGB(229, 57, 53), null));
      elements.put("Chart.Quality.Proxy", new ThemeElement(new RGB(30, 136, 229), null));
      elements.put("Chart.Selection", new ThemeElement(new RGB(0, 0, 128), null));
      elements.put("Dashboard", new ThemeElement(new RGB(53, 53, 53), null));
      elements.put("DeviceView.Port", new ThemeElement(new RGB(64, 64, 64), null));
      elements.put("DeviceView.PortHighlight", new ThemeElement(new RGB(39, 96, 138), null));
      elements.put("JSON.Builtin", new ThemeElement(null, new RGB(86, 124, 113)));
      elements.put("JSON.Key", new ThemeElement(null, new RGB(132, 217, 254)));
      elements.put("JSON.Number", new ThemeElement(null, new RGB(181, 176, 101)));
      elements.put("JSON.String", new ThemeElement(null, new RGB(160, 143, 120)));
      elements.put("List.DisabledItem", new ThemeElement(null, new RGB(96, 96, 96)));
      elements.put("List.Error", new ThemeElement(null, new RGB(220, 35, 61)));
      elements.put("Map.Border", new ThemeElement(null, new RGB(128, 128, 128)));
      elements.put("Map.GroupBox", new ThemeElement(null, new RGB(255, 255, 255)));
      elements.put("Map.LastValues", new ThemeElement(null, new RGB(128, 200, 128)));
      elements.put("Map.ObjectTooltip", new ThemeElement(new RGB(48, 54, 64), new RGB(224, 228, 235)));
      elements.put("MessageArea.Error", new ThemeElement(new RGB(120, 62, 52), new RGB(169, 25, 0)));
      elements.put("MessageArea.Info", new ThemeElement(new RGB(21, 94, 122), new RGB(26, 143, 189)));
      elements.put("MessageArea.Success", new ThemeElement(new RGB(67, 116, 24), new RGB(77, 164, 0)));
      elements.put("MessageArea.Warning", new ThemeElement(new RGB(157, 126, 0), new RGB(241, 196, 14)));
      elements.put("FloorPlan", new ThemeElement(new RGB(40, 40, 40), new RGB(224, 224, 224)));
      elements.put("FloorPlan.Floor", new ThemeElement(new RGB(58, 58, 58), new RGB(190, 190, 190)));
      elements.put("FloorPlan.Grid", new ThemeElement(null, new RGB(90, 90, 90)));
      elements.put("FloorPlan.Element", new ThemeElement(new RGB(96, 96, 96), new RGB(160, 160, 160)));
      elements.put("FloorPlan.Rack", new ThemeElement(null, new RGB(230, 230, 230)));
      elements.put("FloorPlan.Warning", new ThemeElement(null, new RGB(255, 80, 80)));
      elements.put("MessageBar", new ThemeElement(new RGB(138, 148, 47), new RGB(0, 0, 0)));
      elements.put("MibExplorer.Header", new ThemeElement(new RGB(64, 64, 64), new RGB(153, 180, 209)));
      elements.put("ObjectTab.Header", new ThemeElement(new RGB(64, 64, 64), new RGB(153, 180, 209)));
      elements.put("ObjectTree.Maintenance", new ThemeElement(null, new RGB(136, 136, 204)));
      elements.put("ObjectTree.Decommissioned", new ThemeElement(null, new RGB(160, 160, 160)));
      elements.put("Rack", new ThemeElement(new RGB(53, 53, 53), new RGB(240, 240, 240)));
      elements.put("Rack.Border", new ThemeElement(new RGB(92, 92, 92), new RGB(92, 92, 92)));
      elements.put("Rack.EmptySpace", new ThemeElement(new RGB(64, 64, 64), null));
      elements.put("RuleEditor", new ThemeElement(new RGB(53, 53, 53), new RGB(240, 240, 240)));
      elements.put("RuleEditor.Title.Disabled", new ThemeElement(new RGB(74, 69, 64), null));
      elements.put("RuleEditor.Title.Error", new ThemeElement(new RGB(110, 64, 56), null));
      elements.put("RuleEditor.Title.Normal", new ThemeElement(new RGB(80, 84, 87), null));
      elements.put("RuleEditor.Title.Selected", new ThemeElement(new RGB(140, 122, 46), null));
      elements.put("RuleEditor.Border.Action", new ThemeElement(new RGB(90, 85, 97), null));
      elements.put("RuleEditor.Border.Condition", new ThemeElement(new RGB(94, 102, 82), null));
      elements.put("RuleEditor.Border.Error", new ThemeElement(new RGB(104, 74, 70), null));
      elements.put("RuleEditor.Border.Explanation", new ThemeElement(new RGB(35, 50, 65), null));
      elements.put("RuleEditor.Border.Rule", new ThemeElement(new RGB(56, 66, 77), null));
      elements.put("ServiceAvailability.Legend", new ThemeElement(null, new RGB(240, 240, 240)));
      elements.put("Status.Normal", new ThemeElement(new RGB(34, 90, 54), new RGB(180, 255, 201)));
      elements.put("Status.Normal.Fill", new ThemeElement(new RGB(74, 191, 118), new RGB(28, 25, 23)));
      elements.put("Status.Warning", new ThemeElement(new RGB(61, 58, 3), new RGB(247, 241, 129)));
      elements.put("Status.Warning.Fill", new ThemeElement(new RGB(238, 229, 51), new RGB(28, 25, 23)));
      elements.put("Status.Minor", new ThemeElement(new RGB(82, 49, 0), new RGB(255, 188, 105)));
      elements.put("Status.Minor.Fill", new ThemeElement(new RGB(245, 158, 11), new RGB(28, 25, 23)));
      elements.put("Status.Major", new ThemeElement(new RGB(101, 40, 0), new RGB(254, 154, 102)));
      elements.put("Status.Major.Fill", new ThemeElement(new RGB(249, 115, 22), new RGB(28, 25, 23)));
      elements.put("Status.Critical", new ThemeElement(new RGB(98, 14, 14), new RGB(252, 165, 165)));
      elements.put("Status.Critical.Fill", new ThemeElement(new RGB(220, 38, 38), new RGB(255, 255, 255)));
      elements.put("Status.Unknown", new ThemeElement(new RGB(42, 54, 70), new RGB(203, 213, 225)));
      elements.put("Status.Unknown.Fill", new ThemeElement(new RGB(148, 163, 184), new RGB(28, 25, 23)));
      elements.put("Status.Unmanaged", new ThemeElement(new RGB(42, 54, 70), new RGB(148, 163, 184)));
      elements.put("Status.Unmanaged.Fill", new ThemeElement(new RGB(100, 116, 139), new RGB(255, 255, 255)));
      elements.put("Status.Disabled", new ThemeElement(new RGB(42, 54, 70), new RGB(148, 163, 184)));
      elements.put("Status.Disabled.Fill", new ThemeElement(new RGB(71, 85, 105), new RGB(255, 255, 255)));
      elements.put("TextInput.Error", new ThemeElement(new RGB(48, 0, 0), null));
      elements.put("Window.Header", new ThemeElement(new RGB(17, 60, 81), new RGB(192, 192, 192), "Metropolis Medium,Segoe UI,Liberation Sans,.AppleSystemUIFont,Verdana,Helvetica", 13));
      elements.put("Window.Header.Highlight", new ThemeElement(new RGB(71, 113, 134), new RGB(192, 192, 192)));
      elements.put("Window.PerspectiveSwitcher", new ThemeElement(new RGB(17, 60, 81), new RGB(240, 240, 240)));
      elements.put("Window.PerspectiveSwitcher.Selection", new ThemeElement(new RGB(0xFF, 0x72, 0x01), new RGB(255, 255, 255)));
      elements.put("Window.PerspectiveSwitcher.Hover", new ThemeElement(new RGB(0, 72, 104), null));
      elements.put("Window.PerspectiveSwitcher.SectionHeader", new ThemeElement(null, new RGB(150, 180, 200)));
   }
}
