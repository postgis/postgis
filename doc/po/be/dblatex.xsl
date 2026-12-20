<?xml version="1.0" encoding="UTF-8"?>
<xsl:stylesheet version="1.0"
  xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
  xmlns:exsl="http://exslt.org/common"
  xmlns:l="http://docbook.sourceforge.net/xmlns/l10n/1.0">

  <!-- Read the literal Belarusian labels without requiring the HTML
       stylesheets for a PDF-only build. dblatex uses lower-case keys
       for admonitions and has no built-in Belarusian locale. -->
  <xsl:variable name="be" select="document('docbook.xsl')//l:l10n[@language='be']"/>
  <xsl:variable name="labels">
    <l:i18n>
      <l:l10n language="be">
        <xsl:copy-of select="$be/*"/>
        <xsl:for-each select="$be/l:gentext">
          <l:gentext key="{translate(@key,'ABCDEFGHIJKLMNOPQRSTUVWXYZ','abcdefghijklmnopqrstuvwxyz')}" text="{@text}"/>
        </xsl:for-each>
        <l:context name="styles">
          <l:template name="person-name" text="first-last"/>
        </l:context>
      </l:l10n>
    </l:i18n>
  </xsl:variable>
  <xsl:param name="local.l10n.xml" select="exsl:node-set($labels)"/>
  <xsl:template name="l10n.language">be</xsl:template>

  <!-- LaTeX itself prints the chapter and contents headings. -->
  <xsl:template name="lang.setup">
    <xsl:text>\def\contentsname{</xsl:text>
    <xsl:value-of select="$be/l:gentext[@key='TableofContents']/@text"/>
    <xsl:text>}&#10;\def\chaptername{</xsl:text>
    <xsl:value-of select="$be/l:gentext[@key='Chapter']/@text"/>
    <xsl:text>}&#10;\def\appendixname{</xsl:text>
    <xsl:value-of select="$be/l:gentext[@key='Appendix']/@text"/>
    <xsl:text>}&#10;</xsl:text>
  </xsl:template>
</xsl:stylesheet>
