<?xml version="1.0" encoding="UTF-8"?>
<xsl:stylesheet version="1.0"
  xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
  xmlns:l="http://docbook.sourceforge.net/xmlns/l10n/1.0">
  <!-- Keep all installed locales. If DocBook lacks Belarusian, use its
       English defaults for any generated text not translated below. -->
  <xsl:param name="catalog"/>
  <xsl:template match="/">
    <xsl:variable name="locales" select="document($catalog)/l:i18n/l:l10n"/>
    <xsl:if test="not($locales[@language='en'])">
      <xsl:message terminate="yes">Cannot read the DocBook locale catalog.</xsl:message>
    </xsl:if>
    <l:i18n>
      <xsl:attribute name="xml:base"><xsl:value-of select="$catalog"/></xsl:attribute>
      <xsl:copy-of select="$locales"/>
      <xsl:if test="not($locales[@language='be'])">
        <l:l10n language="be" href="{$locales[@language='en']/@href}">
          <l:gentext key="Chapter" text="Раздзел"/>
          <l:gentext key="Appendix" text="Дадатак"/>
          <l:gentext key="TableofContents" text="Змест"/>
          <l:gentext key="nav-prev" text="Назад"/>
          <l:gentext key="nav-next" text="Далей"/>
          <l:gentext key="nav-home" text="На галоўную"/>
          <l:gentext key="nav-up" text="Уверх"/>
          <l:gentext key="RefName" text="Назва"/>
          <l:gentext key="RefSynopsisDiv" text="Сінтаксіс"/>
          <l:gentext key="Abstract" text="Анатацыя"/>
          <l:gentext key="Note" text="Заўвага"/>
          <l:gentext key="Warning" text="Папярэджанне"/>
          <l:gentext key="Important" text="Важна"/>
          <l:gentext key="Caution" text="Асцярожна"/>
          <l:gentext key="Tip" text="Парада"/>
          <l:gentext key="Index" text="Прадметны паказальнік"/>
          <l:gentext key="index symbols" text="Сімвалы"/>
          <l:gentext key="ListofTables" text="Спіс табліц"/>
          <l:gentext key="ListofExamples" text="Спіс прыкладаў"/>
          <l:gentext key="ListofFigures" text="Спіс малюнкаў"/>
          <l:dingbat key="startquote" text="«"/>
          <l:dingbat key="endquote" text="»"/>
          <l:dingbat key="nestedstartquote" text="„"/>
          <l:dingbat key="nestedendquote" text="“"/>
          <l:context name="title">
            <l:template name="chapter" text="Раздзел&#160;%n.&#160;%t"/>
            <l:template name="appendix" text="Дадатак&#160;%n.&#160;%t"/>
            <l:template name="table" text="Табліца&#160;%n.&#160;%t"/>
            <l:template name="example" text="Прыклад&#160;%n.&#160;%t"/>
            <l:template name="figure" text="Малюнак&#160;%n.&#160;%t"/>
          </l:context>
          <l:context name="title-numbered">
            <l:template name="chapter" text="Раздзел&#160;%n.&#160;%t"/>
            <l:template name="appendix" text="Дадатак&#160;%n.&#160;%t"/>
          </l:context>
          <l:context name="xref">
            <l:template name="section" text="падраздзел «%t»"/>
          </l:context>
          <l:context name="xref-number">
            <l:template name="chapter" text="раздзел&#160;%n"/>
            <l:template name="section" text="падраздзел&#160;%n"/>
            <l:template name="appendix" text="дадатак&#160;%n"/>
            <l:template name="table" text="табліца&#160;%n"/>
            <l:template name="example" text="прыклад&#160;%n"/>
            <l:template name="figure" text="малюнак&#160;%n"/>
          </l:context>
          <l:context name="xref-number-and-title">
            <l:template name="chapter" text="раздзел&#160;%n «%t»"/>
            <l:template name="section" text="падраздзел&#160;%n «%t»"/>
            <l:template name="appendix" text="дадатак&#160;%n «%t»"/>
            <l:template name="table" text="табліца&#160;%n «%t»"/>
            <l:template name="example" text="прыклад&#160;%n «%t»"/>
            <l:template name="figure" text="малюнак&#160;%n «%t»"/>
          </l:context>
        </l:l10n>
      </xsl:if>
    </l:i18n>
  </xsl:template>
</xsl:stylesheet>
